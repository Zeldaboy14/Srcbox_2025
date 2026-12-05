//========= Srcbox ============================================================//
//
// Purpose: Linux support for the engine patches: the MinHook port
//          (thirdparty/minhook) and the Windows call look-alikes declared in
//          public/srcbox_winshim.h. Built only on POSIX (engine_patches_base.vpc).
//
//=============================================================================//

#ifndef _WIN32

// ---- MinHook (Linux port) --------------------------------------------------

#include "../thirdparty/minhook/posix/minhook_posix_compat.h"
#include "../thirdparty/minhook/src/hde/hde64.c"
#include "../thirdparty/minhook/src/trampoline.c"
#include "../thirdparty/minhook/posix/buffer_posix.cpp"
#include "../thirdparty/minhook/posix/hook_posix.cpp"

// ---- srcbox_winshim.h ------------------------------------------------------

#include "srcbox_winshim.h"

#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>

int MH_PosixQueryProtection( const void *pAddress );	// buffer_posix.cpp

namespace
{
	struct ModuleSearch_t
	{
		const char *m_pszNames[ 4 ];
		uintptr_t m_Base;
	};

	int FindModuleCallback( struct dl_phdr_info *pInfo, size_t, void *pData )
	{
		ModuleSearch_t *pSearch = (ModuleSearch_t *)pData;
		if ( !pInfo->dlpi_name || !pInfo->dlpi_name[ 0 ] )
			return 0;

		const char *pszBase = strrchr( pInfo->dlpi_name, '/' );
		pszBase = pszBase ? pszBase + 1 : pInfo->dlpi_name;
		for ( int i = 0; i < 4 && pSearch->m_pszNames[ i ]; i++ )
		{
			if ( strcmp( pszBase, pSearch->m_pszNames[ i ] ) == 0 )
			{
				pSearch->m_Base = (uintptr_t)pInfo->dlpi_addr;
				return 1;
			}
		}
		return 0;
	}

	struct RangeSearch_t
	{
		uintptr_t m_Base;
		SrcboxCodeRange_t *m_pRanges;
		int m_nMax;
		int m_nCount;
	};

	int CodeRangeCallback( struct dl_phdr_info *pInfo, size_t, void *pData )
	{
		RangeSearch_t *pSearch = (RangeSearch_t *)pData;
		if ( (uintptr_t)pInfo->dlpi_addr != pSearch->m_Base )
			return 0;

		for ( int i = 0; i < pInfo->dlpi_phnum; i++ )
		{
			const ElfW( Phdr ) &ph = pInfo->dlpi_phdr[ i ];
			if ( ph.p_type != PT_LOAD || !( ph.p_flags & PF_X ) )
				continue;
			if ( pSearch->m_nCount < pSearch->m_nMax )
			{
				pSearch->m_pRanges[ pSearch->m_nCount ].m_pStart = (unsigned char *)( pInfo->dlpi_addr + ph.p_vaddr );
				pSearch->m_pRanges[ pSearch->m_nCount ].m_nSize = ph.p_memsz;
			}
			pSearch->m_nCount++;
		}
		return 1;
	}

	int ToPosixProt( DWORD nProtect )
	{
		switch ( nProtect )
		{
		case PAGE_NOACCESS:				return PROT_NONE;
		case PAGE_READONLY:				return PROT_READ;
		case PAGE_READWRITE:			return PROT_READ | PROT_WRITE;
		case PAGE_EXECUTE:				return PROT_EXEC;
		case PAGE_EXECUTE_READ:			return PROT_READ | PROT_EXEC;
		case PAGE_EXECUTE_READWRITE:	return PROT_READ | PROT_WRITE | PROT_EXEC;
		}
		return PROT_READ | PROT_WRITE | PROT_EXEC;
	}

	DWORD FromPosixProt( int prot )
	{
		bool r = ( prot & PROT_READ ) != 0, w = ( prot & PROT_WRITE ) != 0, x = ( prot & PROT_EXEC ) != 0;
		if ( x )
			return w ? PAGE_EXECUTE_READWRITE : ( r ? PAGE_EXECUTE_READ : PAGE_EXECUTE );
		if ( w )
			return PAGE_READWRITE;
		return r ? PAGE_READONLY : PAGE_NOACCESS;
	}
}

HMODULE GetModuleHandleA( const char *pszModuleName )
{
	if ( !pszModuleName || !pszModuleName[ 0 ] )
		return 0;

	// "engine.dll" -> "engine"
	char szStem[ 128 ];
	const char *pszSlash = strrchr( pszModuleName, '/' );
	const char *pszBack = strrchr( pszModuleName, '\\' );
	if ( pszBack && ( !pszSlash || pszBack > pszSlash ) )
		pszSlash = pszBack;
	snprintf( szStem, sizeof( szStem ), "%s", pszSlash ? pszSlash + 1 : pszModuleName );	// strncpy is banned ( -Dstrncpy=use_Q_strncpy_instead )
	char *pszExt = strrchr( szStem, '.' );
	if ( pszExt && ( strcasecmp( pszExt, ".dll" ) == 0 || strcasecmp( pszExt, ".so" ) == 0 ) )
		*pszExt = 0;
	for ( char *p = szStem; *p; p++ )
		*p = (char)tolower( (unsigned char)*p );

	char szNames[ 3 ][ 160 ];
	snprintf( szNames[ 0 ], sizeof( szNames[ 0 ] ), "%s.so", szStem );
	snprintf( szNames[ 1 ], sizeof( szNames[ 1 ] ), "lib%s.so", szStem );
	snprintf( szNames[ 2 ], sizeof( szNames[ 2 ] ), "%s_client.so", szStem );

	ModuleSearch_t search;
	search.m_pszNames[ 0 ] = szNames[ 0 ];
	search.m_pszNames[ 1 ] = szNames[ 1 ];
	search.m_pszNames[ 2 ] = szNames[ 2 ];
	search.m_pszNames[ 3 ] = NULL;
	search.m_Base = 0;
	dl_iterate_phdr( FindModuleCallback, &search );
	return (HMODULE)search.m_Base;
}

int Srcbox_GetModuleCodeRanges( HMODULE hModule, SrcboxCodeRange_t *pRanges, int nMaxRanges )
{
	if ( !hModule )
		return 0;

	RangeSearch_t search;
	search.m_Base = (uintptr_t)hModule;
	search.m_pRanges = pRanges;
	search.m_nMax = nMaxRanges;
	search.m_nCount = 0;
	dl_iterate_phdr( CodeRangeCallback, &search );
	return search.m_nCount < nMaxRanges ? search.m_nCount : nMaxRanges;
}

BOOL VirtualProtect( void *pAddress, size_t nSize, DWORD nNewProtect, DWORD *pOldProtect )
{
	const uintptr_t pageSize = (uintptr_t)sysconf( _SC_PAGESIZE );
	uintptr_t start = (uintptr_t)pAddress & ~( pageSize - 1 );
	uintptr_t end = ( (uintptr_t)pAddress + nSize + pageSize - 1 ) & ~( pageSize - 1 );

	int oldProt = MH_PosixQueryProtection( (void *)start );
	if ( oldProt < 0 )
		return FALSE;
	if ( mprotect( (void *)start, end - start, ToPosixProt( nNewProtect ) ) != 0 )
		return FALSE;
	if ( pOldProtect )
		*pOldProtect = FromPosixProt( oldProt );
	return TRUE;
}

BOOL FlushInstructionCache( HANDLE, const void *pAddress, size_t nSize )
{
	__builtin___clear_cache( (char *)pAddress, (char *)pAddress + nSize );
	return TRUE;
}

HANDLE GetCurrentProcess()
{
	return (HANDLE)(intptr_t)-1;
}

#endif // !_WIN32
