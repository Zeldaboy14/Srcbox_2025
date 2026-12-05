//========= Srcbox ============================================================//
//
// Purpose: MinHook's public API (src/hook.c) for Linux.
//
// Same API and behaviour as upstream, with two differences:
//  - Code is made writable with mprotect, and its original protection
//    (read from /proc/self/maps) is put back afterwards.
//  - Other threads aren't suspended while a hook is written. Upstream freezes
//    every thread and moves any instruction pointer that sits inside the bytes
//    being replaced; Srcbox creates and enables its hooks while the game DLLs
//    load, before anything runs the hooked functions, so this port doesn't.
//
// Based on MinHook (c) 2009-2017 Tsuda Kageyu, BSD 2-clause, see ../LICENSE.txt
//
//=============================================================================//

#include "minhook_posix_compat.h"
#include "MinHook.h"
#include "../src/buffer.h"
#include "../src/trampoline.h"

#include <sys/mman.h>
#include <unistd.h>
#include <pthread.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <limits.h>

#ifndef ARRAYSIZE
#define ARRAYSIZE( A ) ( sizeof( A ) / sizeof( ( A )[ 0 ] ) )
#endif

int MH_PosixQueryProtection( const void *pAddress );	// buffer_posix.cpp

// Initial capacity of the HOOK_ENTRY buffer.
#define INITIAL_HOOK_CAPACITY 32

// Special hook position values.
#define INVALID_HOOK_POS UINT_MAX
#define ALL_HOOKS_POS UINT_MAX


// Hook information.
typedef struct _HOOK_ENTRY
{
	LPVOID pTarget;			// Address of the target function.
	LPVOID pDetour;			// Address of the detour or relay function.
	LPVOID pTrampoline;		// Address of the trampoline function.
	UINT8 backup[ 8 ];		// Original prologue of the target function.

	UINT8 patchAbove : 1;	// Uses the hot patch area.
	UINT8 isEnabled : 1;	// Enabled.
	UINT8 queueEnable : 1;	// Queued for enabling/disabling when != isEnabled.

	UINT nIP : 4;			// Count of the instruction boundaries.
	UINT8 oldIPs[ 8 ];		// Instruction boundaries of the target function.
	UINT8 newIPs[ 8 ];		// Instruction boundaries of the trampoline function.
} HOOK_ENTRY, *PHOOK_ENTRY;

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool g_bInitialized = false;

// Hook entries.
static struct
{
	PHOOK_ENTRY pItems;	// Data heap
	UINT capacity;		// Size of allocated data heap, items
	UINT size;			// Actual number of data items
} g_hooks;

//-------------------------------------------------------------------------
static UINT FindHookEntry( LPVOID pTarget )
{
	for ( UINT i = 0; i < g_hooks.size; ++i )
	{
		if ( (ULONG_PTR)pTarget == (ULONG_PTR)g_hooks.pItems[ i ].pTarget )
			return i;
	}
	return INVALID_HOOK_POS;
}

//-------------------------------------------------------------------------
static PHOOK_ENTRY AddHookEntry()
{
	if ( g_hooks.pItems == NULL )
	{
		g_hooks.capacity = INITIAL_HOOK_CAPACITY;
		g_hooks.pItems = (PHOOK_ENTRY)malloc( g_hooks.capacity * sizeof( HOOK_ENTRY ) );
		if ( g_hooks.pItems == NULL )
			return NULL;
	}
	else if ( g_hooks.size >= g_hooks.capacity )
	{
		PHOOK_ENTRY p = (PHOOK_ENTRY)realloc( g_hooks.pItems, ( g_hooks.capacity * 2 ) * sizeof( HOOK_ENTRY ) );
		if ( p == NULL )
			return NULL;
		g_hooks.capacity *= 2;
		g_hooks.pItems = p;
	}
	return &g_hooks.pItems[ g_hooks.size++ ];
}

//-------------------------------------------------------------------------
static VOID DeleteHookEntry( UINT pos )
{
	if ( pos < g_hooks.size - 1 )
		g_hooks.pItems[ pos ] = g_hooks.pItems[ g_hooks.size - 1 ];

	g_hooks.size--;

	if ( g_hooks.capacity / 2 >= INITIAL_HOOK_CAPACITY && g_hooks.capacity / 2 >= g_hooks.size )
	{
		PHOOK_ENTRY p = (PHOOK_ENTRY)realloc( g_hooks.pItems, ( g_hooks.capacity / 2 ) * sizeof( HOOK_ENTRY ) );
		if ( p == NULL )
			return;
		g_hooks.capacity /= 2;
		g_hooks.pItems = p;
	}
}

//-------------------------------------------------------------------------
// Writes nSize bytes at pDest, making its page(s) writable for the duration.
static bool WriteCode( LPVOID pDest, const void *pSrc, size_t nSize )
{
	const uintptr_t pageSize = (uintptr_t)sysconf( _SC_PAGESIZE );
	uintptr_t first = (uintptr_t)pDest & ~( pageSize - 1 );
	uintptr_t last = ( (uintptr_t)pDest + nSize - 1 ) & ~( pageSize - 1 );

	// A patch is at most 7 bytes, so it spans one or two pages
	int oldProt[ 2 ];
	int nPages = ( last == first ) ? 1 : 2;
	for ( int i = 0; i < nPages; i++ )
	{
		oldProt[ i ] = MH_PosixQueryProtection( (void *)( first + i * pageSize ) );
		if ( oldProt[ i ] < 0 )
			return false;
	}

	for ( int i = 0; i < nPages; i++ )
	{
		if ( mprotect( (void *)( first + i * pageSize ), pageSize, PROT_READ | PROT_WRITE | PROT_EXEC ) != 0 )
		{
			for ( int j = 0; j < i; j++ )
				mprotect( (void *)( first + j * pageSize ), pageSize, oldProt[ j ] );
			return false;
		}
	}

	memcpy( pDest, pSrc, nSize );

	for ( int i = 0; i < nPages; i++ )
		mprotect( (void *)( first + i * pageSize ), pageSize, oldProt[ i ] );

	__builtin___clear_cache( (char *)pDest, (char *)pDest + nSize );
	return true;
}

//-------------------------------------------------------------------------
static MH_STATUS EnableHookLL( UINT pos, BOOL enable )
{
	PHOOK_ENTRY pHook = &g_hooks.pItems[ pos ];
	size_t patchSize = sizeof( JMP_REL );
	LPBYTE pPatchTarget = (LPBYTE)pHook->pTarget;

	if ( pHook->patchAbove )
	{
		pPatchTarget -= sizeof( JMP_REL );
		patchSize += sizeof( JMP_REL_SHORT );
	}

	UINT8 code[ 8 ];
	if ( enable )
	{
		PJMP_REL pJmp = (PJMP_REL)code;
		pJmp->opcode = 0xE9;
		pJmp->operand = (UINT32)( (LPBYTE)pHook->pDetour - ( pPatchTarget + sizeof( JMP_REL ) ) );

		if ( pHook->patchAbove )
		{
			PJMP_REL_SHORT pShortJmp = (PJMP_REL_SHORT)( code + sizeof( JMP_REL ) );
			pShortJmp->opcode = 0xEB;
			pShortJmp->operand = (UINT8)( 0 - ( sizeof( JMP_REL_SHORT ) + sizeof( JMP_REL ) ) );
		}
	}
	else
	{
		memcpy( code, pHook->backup, patchSize );
	}

	if ( !WriteCode( pPatchTarget, code, patchSize ) )
		return MH_ERROR_MEMORY_PROTECT;

	pHook->isEnabled = enable ? 1 : 0;
	pHook->queueEnable = enable ? 1 : 0;
	return MH_OK;
}

//-------------------------------------------------------------------------
static MH_STATUS EnableAllHooksLL( BOOL enable )
{
	for ( UINT i = 0; i < g_hooks.size; ++i )
	{
		if ( (BOOL)g_hooks.pItems[ i ].isEnabled != enable )
		{
			MH_STATUS status = EnableHookLL( i, enable );
			if ( status != MH_OK )
				return status;
		}
	}
	return MH_OK;
}

//-------------------------------------------------------------------------
MH_STATUS WINAPI MH_Initialize( VOID )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );
	if ( !g_bInitialized )
	{
		InitializeBuffer();
		g_bInitialized = true;
	}
	else
	{
		status = MH_ERROR_ALREADY_INITIALIZED;
	}
	pthread_mutex_unlock( &g_mutex );
	return status;
}

//-------------------------------------------------------------------------
MH_STATUS WINAPI MH_Uninitialize( VOID )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );
	if ( g_bInitialized )
	{
		status = EnableAllHooksLL( FALSE );
		if ( status == MH_OK )
		{
			// Free the internal function buffer.
			UninitializeBuffer();
			free( g_hooks.pItems );
			g_hooks.pItems = NULL;
			g_hooks.capacity = 0;
			g_hooks.size = 0;
			g_bInitialized = false;
		}
	}
	else
	{
		status = MH_ERROR_NOT_INITIALIZED;
	}
	pthread_mutex_unlock( &g_mutex );
	return status;
}

//-------------------------------------------------------------------------
MH_STATUS WINAPI MH_CreateHook( LPVOID pTarget, LPVOID pDetour, LPVOID *ppOriginal )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );

	if ( !g_bInitialized )
	{
		status = MH_ERROR_NOT_INITIALIZED;
	}
	else if ( !IsExecutableAddress( pTarget ) || !IsExecutableAddress( pDetour ) )
	{
		status = MH_ERROR_NOT_EXECUTABLE;
	}
	else if ( FindHookEntry( pTarget ) != INVALID_HOOK_POS )
	{
		status = MH_ERROR_ALREADY_CREATED;
	}
	else
	{
		LPVOID pBuffer = AllocateBuffer( pTarget );
		if ( pBuffer == NULL )
		{
			status = MH_ERROR_MEMORY_ALLOC;
		}
		else
		{
			TRAMPOLINE ct;
			ct.pTarget = pTarget;
			ct.pDetour = pDetour;
			ct.pTrampoline = pBuffer;
			if ( !CreateTrampolineFunction( &ct ) )
			{
				FreeBuffer( pBuffer );
				status = MH_ERROR_UNSUPPORTED_FUNCTION;
			}
			else
			{
				PHOOK_ENTRY pHook = AddHookEntry();
				if ( pHook == NULL )
				{
					FreeBuffer( pBuffer );
					status = MH_ERROR_MEMORY_ALLOC;
				}
				else
				{
					pHook->pTarget = ct.pTarget;
#if defined( __x86_64__ )
					pHook->pDetour = ct.pRelay;
#else
					pHook->pDetour = ct.pDetour;
#endif
					pHook->pTrampoline = ct.pTrampoline;
					pHook->patchAbove = ct.patchAbove;
					pHook->isEnabled = FALSE;
					pHook->queueEnable = FALSE;
					pHook->nIP = ct.nIP;
					memcpy( pHook->oldIPs, ct.oldIPs, ARRAYSIZE( ct.oldIPs ) );
					memcpy( pHook->newIPs, ct.newIPs, ARRAYSIZE( ct.newIPs ) );

					// Back up the target function.
					if ( ct.patchAbove )
						memcpy( pHook->backup, (LPBYTE)pTarget - sizeof( JMP_REL ), sizeof( JMP_REL ) + sizeof( JMP_REL_SHORT ) );
					else
						memcpy( pHook->backup, pTarget, sizeof( JMP_REL ) );

					if ( ppOriginal != NULL )
						*ppOriginal = pHook->pTrampoline;
				}
			}
		}
	}

	pthread_mutex_unlock( &g_mutex );
	return status;
}

//-------------------------------------------------------------------------
MH_STATUS WINAPI MH_RemoveHook( LPVOID pTarget )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );

	if ( !g_bInitialized )
	{
		status = MH_ERROR_NOT_INITIALIZED;
	}
	else
	{
		UINT pos = FindHookEntry( pTarget );
		if ( pos == INVALID_HOOK_POS )
		{
			status = MH_ERROR_NOT_CREATED;
		}
		else
		{
			if ( g_hooks.pItems[ pos ].isEnabled )
				status = EnableHookLL( pos, FALSE );

			if ( status == MH_OK )
			{
				FreeBuffer( g_hooks.pItems[ pos ].pTrampoline );
				DeleteHookEntry( pos );
			}
		}
	}

	pthread_mutex_unlock( &g_mutex );
	return status;
}

//-------------------------------------------------------------------------
static MH_STATUS EnableHook( LPVOID pTarget, BOOL enable )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );

	if ( !g_bInitialized )
	{
		status = MH_ERROR_NOT_INITIALIZED;
	}
	else if ( pTarget == MH_ALL_HOOKS )
	{
		status = EnableAllHooksLL( enable );
	}
	else
	{
		UINT pos = FindHookEntry( pTarget );
		if ( pos == INVALID_HOOK_POS )
			status = MH_ERROR_NOT_CREATED;
		else if ( (BOOL)g_hooks.pItems[ pos ].isEnabled == enable )
			status = enable ? MH_ERROR_ENABLED : MH_ERROR_DISABLED;
		else
			status = EnableHookLL( pos, enable );
	}

	pthread_mutex_unlock( &g_mutex );
	return status;
}

MH_STATUS WINAPI MH_EnableHook( LPVOID pTarget )
{
	return EnableHook( pTarget, TRUE );
}

MH_STATUS WINAPI MH_DisableHook( LPVOID pTarget )
{
	return EnableHook( pTarget, FALSE );
}

//-------------------------------------------------------------------------
static MH_STATUS QueueHook( LPVOID pTarget, BOOL queueEnable )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );

	if ( !g_bInitialized )
	{
		status = MH_ERROR_NOT_INITIALIZED;
	}
	else if ( pTarget == MH_ALL_HOOKS )
	{
		for ( UINT i = 0; i < g_hooks.size; ++i )
			g_hooks.pItems[ i ].queueEnable = queueEnable ? 1 : 0;
	}
	else
	{
		UINT pos = FindHookEntry( pTarget );
		if ( pos == INVALID_HOOK_POS )
			status = MH_ERROR_NOT_CREATED;
		else
			g_hooks.pItems[ pos ].queueEnable = queueEnable ? 1 : 0;
	}

	pthread_mutex_unlock( &g_mutex );
	return status;
}

MH_STATUS WINAPI MH_QueueEnableHook( LPVOID pTarget )
{
	return QueueHook( pTarget, TRUE );
}

MH_STATUS WINAPI MH_QueueDisableHook( LPVOID pTarget )
{
	return QueueHook( pTarget, FALSE );
}

//-------------------------------------------------------------------------
MH_STATUS WINAPI MH_ApplyQueued( VOID )
{
	MH_STATUS status = MH_OK;
	pthread_mutex_lock( &g_mutex );

	if ( !g_bInitialized )
	{
		status = MH_ERROR_NOT_INITIALIZED;
	}
	else
	{
		for ( UINT i = 0; i < g_hooks.size; ++i )
		{
			PHOOK_ENTRY pHook = &g_hooks.pItems[ i ];
			if ( pHook->isEnabled != pHook->queueEnable )
			{
				status = EnableHookLL( i, pHook->queueEnable );
				if ( status != MH_OK )
					break;
			}
		}
	}

	pthread_mutex_unlock( &g_mutex );
	return status;
}

//-------------------------------------------------------------------------
// pszModule is a library name ("libfoo.so"); it must already be loaded.
MH_STATUS WINAPI MH_CreateHookApiEx( LPCWSTR pszModule, LPCSTR pszProcName, LPVOID pDetour, LPVOID *ppOriginal, LPVOID *ppTarget )
{
	char szModule[ 260 ];
	if ( wcstombs( szModule, pszModule, sizeof( szModule ) ) == (size_t)-1 )
		return MH_ERROR_MODULE_NOT_FOUND;
	szModule[ sizeof( szModule ) - 1 ] = 0;

	void *hModule = dlopen( szModule, RTLD_LAZY | RTLD_NOLOAD );
	if ( hModule == NULL )
		return MH_ERROR_MODULE_NOT_FOUND;

	LPVOID pTarget = dlsym( hModule, pszProcName );
	dlclose( hModule );
	if ( pTarget == NULL )
		return MH_ERROR_FUNCTION_NOT_FOUND;

	if ( ppTarget != NULL )
		*ppTarget = pTarget;

	return MH_CreateHook( pTarget, pDetour, ppOriginal );
}

MH_STATUS WINAPI MH_CreateHookApi( LPCWSTR pszModule, LPCSTR pszProcName, LPVOID pDetour, LPVOID *ppOriginal )
{
	return MH_CreateHookApiEx( pszModule, pszProcName, pDetour, ppOriginal, NULL );
}

//-------------------------------------------------------------------------
const char *WINAPI MH_StatusToString( MH_STATUS status )
{
#define MH_ST2STR( x ) \
	case x:            \
		return #x;

	switch ( status )
	{
		MH_ST2STR( MH_UNKNOWN )
		MH_ST2STR( MH_OK )
		MH_ST2STR( MH_ERROR_ALREADY_INITIALIZED )
		MH_ST2STR( MH_ERROR_NOT_INITIALIZED )
		MH_ST2STR( MH_ERROR_ALREADY_CREATED )
		MH_ST2STR( MH_ERROR_NOT_CREATED )
		MH_ST2STR( MH_ERROR_ENABLED )
		MH_ST2STR( MH_ERROR_DISABLED )
		MH_ST2STR( MH_ERROR_NOT_EXECUTABLE )
		MH_ST2STR( MH_ERROR_UNSUPPORTED_FUNCTION )
		MH_ST2STR( MH_ERROR_MEMORY_ALLOC )
		MH_ST2STR( MH_ERROR_MEMORY_PROTECT )
		MH_ST2STR( MH_ERROR_MODULE_NOT_FOUND )
		MH_ST2STR( MH_ERROR_FUNCTION_NOT_FOUND )
	}

#undef MH_ST2STR

	return "(unknown)";
}
