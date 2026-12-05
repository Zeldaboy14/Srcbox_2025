//========= Srcbox ============================================================//
//
// Purpose: MinHook's memory buffer (src/buffer.c) for Linux.
//
// Same job and layout as upstream: trampolines live in 64-byte slots carved
// out of 4 KB blocks, and on x64 each block has to sit within 1 GB of the
// function it hooks so a 32-bit relative jump reaches it. Windows finds free
// address space with VirtualQuery; here the free gaps come from
// /proc/self/maps and the block is mapped there with MAP_FIXED_NOREPLACE.
//
// Based on MinHook (c) 2009-2017 Tsuda Kageyu, BSD 2-clause, see ../LICENSE.txt
//
//=============================================================================//

#include "minhook_posix_compat.h"
#include "../src/buffer.h"

#include <sys/mman.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000	// Linux 4.17+; older kernels treat it as a plain hint
#endif

// Size of each memory block. (= page size of VirtualAlloc)
#define MEMORY_BLOCK_SIZE 0x1000

// Max range for seeking a memory block. (= 1024MB)
#define MAX_MEMORY_RANGE 0x40000000

// Memory slot.
typedef struct _MEMORY_SLOT
{
	union
	{
		struct _MEMORY_SLOT *pNext;
		UINT8 buffer[ MEMORY_SLOT_SIZE ];
	};
} MEMORY_SLOT, *PMEMORY_SLOT;

// Memory block info. Placed at the head of each block.
typedef struct _MEMORY_BLOCK
{
	struct _MEMORY_BLOCK *pNext;
	PMEMORY_SLOT pFree;			// First element of the free slot list.
	UINT usedCount;
} MEMORY_BLOCK, *PMEMORY_BLOCK;

// First element of the memory block list.
static PMEMORY_BLOCK g_pMemoryBlocks = NULL;

//-------------------------------------------------------------------------
// /proc/self/maps
//-------------------------------------------------------------------------
struct MHMapRange_t
{
	uintptr_t start;
	uintptr_t end;
	int prot;	// PROT_* bits
};

// Reads the process's mappings, in address order. Returns the count, or -1.
// The caller frees *ppRanges.
static int MH_ReadMaps( MHMapRange_t **ppRanges )
{
	*ppRanges = NULL;
	FILE *fp = fopen( "/proc/self/maps", "r" );
	if ( !fp )
		return -1;

	int nCount = 0, nMax = 0;
	MHMapRange_t *pRanges = NULL;
	char szLine[ 512 ];
	while ( fgets( szLine, sizeof( szLine ), fp ) )
	{
		unsigned long start, end;
		char perms[ 8 ] = { 0 };
		if ( sscanf( szLine, "%lx-%lx %7s", &start, &end, perms ) != 3 )
			continue;

		if ( nCount == nMax )
		{
			nMax = nMax ? nMax * 2 : 256;
			MHMapRange_t *pNew = (MHMapRange_t *)realloc( pRanges, nMax * sizeof( MHMapRange_t ) );
			if ( !pNew )
			{
				free( pRanges );
				fclose( fp );
				return -1;
			}
			pRanges = pNew;
		}

		MHMapRange_t &r = pRanges[ nCount++ ];
		r.start = start;
		r.end = end;
		r.prot = ( perms[ 0 ] == 'r' ? PROT_READ : 0 ) | ( perms[ 1 ] == 'w' ? PROT_WRITE : 0 ) | ( perms[ 2 ] == 'x' ? PROT_EXEC : 0 );
	}
	fclose( fp );
	*ppRanges = pRanges;
	return nCount;
}

// The protection of the page holding pAddress, or -1 if it isn't mapped.
// Also used by hook_posix.cpp to restore a page after patching it.
int MH_PosixQueryProtection( const void *pAddress )
{
	MHMapRange_t *pRanges;
	int nCount = MH_ReadMaps( &pRanges );
	int prot = -1;
	for ( int i = 0; i < nCount; i++ )
	{
		if ( (uintptr_t)pAddress >= pRanges[ i ].start && (uintptr_t)pAddress < pRanges[ i ].end )
		{
			prot = pRanges[ i ].prot;
			break;
		}
	}
	free( pRanges );
	return prot;
}

//-------------------------------------------------------------------------
VOID InitializeBuffer( VOID )
{
	// Nothing to do for now.
}

//-------------------------------------------------------------------------
VOID UninitializeBuffer( VOID )
{
	PMEMORY_BLOCK pBlock = g_pMemoryBlocks;
	g_pMemoryBlocks = NULL;

	while ( pBlock )
	{
		PMEMORY_BLOCK pNext = pBlock->pNext;
		munmap( pBlock, MEMORY_BLOCK_SIZE );
		pBlock = pNext;
	}
}

//-------------------------------------------------------------------------
#if defined( __x86_64__ )
struct MHCandidate_t
{
	uintptr_t addr;
	uintptr_t dist;
};

static int MH_CompareCandidates( const void *a, const void *b )
{
	uintptr_t da = ( (const MHCandidate_t *)a )->dist, db = ( (const MHCandidate_t *)b )->dist;
	return da < db ? -1 : ( da > db ? 1 : 0 );
}

// Maps a block in the free gap closest to pOrigin, within MAX_MEMORY_RANGE of it.
static LPVOID MH_MapBlockNear( LPVOID pOrigin )
{
	const uintptr_t origin = (uintptr_t)pOrigin;
	const uintptr_t granularity = (uintptr_t)sysconf( _SC_PAGESIZE ) > MEMORY_BLOCK_SIZE ? (uintptr_t)sysconf( _SC_PAGESIZE ) : MEMORY_BLOCK_SIZE;
	uintptr_t minAddr = origin > MAX_MEMORY_RANGE ? origin - MAX_MEMORY_RANGE : granularity;
	uintptr_t maxAddr = origin + MAX_MEMORY_RANGE;
	if ( minAddr < 0x10000 )
		minAddr = 0x10000;	// stay clear of mmap_min_addr

	MHMapRange_t *pRanges;
	int nCount = MH_ReadMaps( &pRanges );
	if ( nCount < 0 )
		return NULL;

	// One candidate per gap: the gap's address closest to the origin
	MHCandidate_t *pCandidates = (MHCandidate_t *)malloc( ( nCount + 1 ) * sizeof( MHCandidate_t ) );
	int nCandidates = 0;
	uintptr_t prevEnd = 0;
	for ( int i = 0; i <= nCount && pCandidates; i++ )
	{
		uintptr_t gapStart = prevEnd;
		uintptr_t gapEnd = i < nCount ? pRanges[ i ].start : maxAddr + MEMORY_BLOCK_SIZE;
		if ( i < nCount )
			prevEnd = pRanges[ i ].end;

		// Clamp to the reachable window
		if ( gapStart < minAddr )
			gapStart = minAddr;
		if ( gapEnd > maxAddr + MEMORY_BLOCK_SIZE )
			gapEnd = maxAddr + MEMORY_BLOCK_SIZE;

		gapStart = ( gapStart + granularity - 1 ) & ~( granularity - 1 );
		if ( gapEnd < MEMORY_BLOCK_SIZE || gapStart > gapEnd - MEMORY_BLOCK_SIZE )
			continue;
		uintptr_t lastStart = ( gapEnd - MEMORY_BLOCK_SIZE ) & ~( granularity - 1 );
		if ( lastStart < gapStart )
			continue;

		uintptr_t addr;
		if ( lastStart <= origin )
			addr = lastStart;		// gap below the origin: its top
		else if ( gapStart >= origin )
			addr = gapStart;		// gap above the origin: its bottom
		else
			addr = origin & ~( granularity - 1 );	// gap around the origin

		pCandidates[ nCandidates ].addr = addr;
		pCandidates[ nCandidates ].dist = addr > origin ? addr - origin : origin - addr;
		nCandidates++;
	}
	free( pRanges );

	LPVOID pResult = NULL;
	if ( pCandidates )
	{
		qsort( pCandidates, nCandidates, sizeof( MHCandidate_t ), MH_CompareCandidates );
		for ( int i = 0; i < nCandidates && !pResult; i++ )
		{
			void *p = mmap( (void *)pCandidates[ i ].addr, MEMORY_BLOCK_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
				MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0 );
			if ( p == MAP_FAILED )
				continue;
			if ( p != (void *)pCandidates[ i ].addr )
			{
				// An old kernel took the address as a hint and put it elsewhere
				uintptr_t got = (uintptr_t)p;
				if ( got < minAddr || got > maxAddr )
				{
					munmap( p, MEMORY_BLOCK_SIZE );
					continue;
				}
			}
			pResult = p;
		}
		free( pCandidates );
	}
	return pResult;
}
#endif

//-------------------------------------------------------------------------
static PMEMORY_BLOCK GetMemoryBlock( LPVOID pOrigin )
{
	PMEMORY_BLOCK pBlock;
#if defined( __x86_64__ )
	ULONG_PTR minAddr = (ULONG_PTR)pOrigin > MAX_MEMORY_RANGE ? (ULONG_PTR)pOrigin - MAX_MEMORY_RANGE : 0;
	ULONG_PTR maxAddr = (ULONG_PTR)pOrigin + MAX_MEMORY_RANGE - MEMORY_BLOCK_SIZE;
#endif

	// Look the registered blocks for a reachable one.
	for ( pBlock = g_pMemoryBlocks; pBlock != NULL; pBlock = pBlock->pNext )
	{
#if defined( __x86_64__ )
		// Ignore the blocks too far.
		if ( (ULONG_PTR)pBlock < minAddr || (ULONG_PTR)pBlock >= maxAddr )
			continue;
#endif
		// The block has at least one unused slot.
		if ( pBlock->pFree != NULL )
			return pBlock;
	}

#if defined( __x86_64__ )
	pBlock = (PMEMORY_BLOCK)MH_MapBlockNear( pOrigin );
#else
	// In x86 mode, a memory block can be placed anywhere.
	pBlock = (PMEMORY_BLOCK)mmap( NULL, MEMORY_BLOCK_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0 );
	if ( pBlock == MAP_FAILED )
		pBlock = NULL;
#endif

	if ( pBlock != NULL )
	{
		// Build a linked list of all the slots.
		PMEMORY_SLOT pSlot = (PMEMORY_SLOT)pBlock + 1;
		pBlock->pFree = NULL;
		pBlock->usedCount = 0;
		do
		{
			pSlot->pNext = pBlock->pFree;
			pBlock->pFree = pSlot;
			pSlot++;
		} while ( (ULONG_PTR)pSlot - (ULONG_PTR)pBlock <= MEMORY_BLOCK_SIZE - MEMORY_SLOT_SIZE );

		pBlock->pNext = g_pMemoryBlocks;
		g_pMemoryBlocks = pBlock;
	}

	return pBlock;
}

//-------------------------------------------------------------------------
LPVOID AllocateBuffer( LPVOID pOrigin )
{
	PMEMORY_SLOT pSlot;
	PMEMORY_BLOCK pBlock = GetMemoryBlock( pOrigin );
	if ( pBlock == NULL )
		return NULL;

	// Remove an unused slot from the list.
	pSlot = pBlock->pFree;
	pBlock->pFree = pSlot->pNext;
	pBlock->usedCount++;
#ifdef _DEBUG
	// Fill the slot with INT3 for debugging.
	memset( pSlot, 0xCC, sizeof( MEMORY_SLOT ) );
#endif
	return pSlot;
}

//-------------------------------------------------------------------------
VOID FreeBuffer( LPVOID pBuffer )
{
	PMEMORY_BLOCK pBlock = g_pMemoryBlocks;
	PMEMORY_BLOCK pPrev = NULL;
	ULONG_PTR pTargetBlock = ( (ULONG_PTR)pBuffer / MEMORY_BLOCK_SIZE ) * MEMORY_BLOCK_SIZE;

	while ( pBlock != NULL )
	{
		if ( (ULONG_PTR)pBlock == pTargetBlock )
		{
			PMEMORY_SLOT pSlot = (PMEMORY_SLOT)pBuffer;
#ifdef _DEBUG
			// Clear the released slot for debugging.
			memset( pSlot, 0x00, sizeof( *pSlot ) );
#endif
			// Restore the released slot to the list.
			pSlot->pNext = pBlock->pFree;
			pBlock->pFree = pSlot;
			pBlock->usedCount--;

			// Free if unused.
			if ( pBlock->usedCount == 0 )
			{
				if ( pPrev )
					pPrev->pNext = pBlock->pNext;
				else
					g_pMemoryBlocks = pBlock->pNext;

				munmap( pBlock, MEMORY_BLOCK_SIZE );
			}

			break;
		}

		pPrev = pBlock;
		pBlock = pBlock->pNext;
	}
}

//-------------------------------------------------------------------------
BOOL IsExecutableAddress( LPVOID pAddress )
{
	int prot = MH_PosixQueryProtection( pAddress );
	return prot >= 0 && ( prot & PROT_EXEC ) ? TRUE : FALSE;
}
