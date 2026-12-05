//========= Srcbox ============================================================//
//
// Purpose: The few Windows calls the engine patches use (engine/engine_patches,
//          srcbox/hooks), for Linux.
//
// On Windows this header only includes <windows.h>. On Linux it declares
// look-alikes, so the patch code keeps one shape:
//  - GetModuleHandleA( "engine.dll" ) finds the loaded engine.so / libengine.so
//    and returns its load address.
//  - VirtualProtect / FlushInstructionCache / GetCurrentProcess map onto
//    mprotect and the compiler's cache flush.
//  - Srcbox_GetModuleCodeRanges lists a module's executable segments, which is
//    what the pattern scanners walk instead of PE section headers.
//
// The PE header walks themselves (IMAGE_DOS_HEADER and friends) stay Windows
// only; each scanner has a POSIX branch built on Srcbox_GetModuleCodeRanges.
//
//=============================================================================//

#ifndef SRCBOX_WINSHIM_H
#define SRCBOX_WINSHIM_H

#ifdef _WIN32
#include <windows.h>
#else

#include <stddef.h>
#include <stdint.h>
#include "tier0/platform.h"		// DWORD, HMODULE, HANDLE, __cdecl, __stdcall
#include "../thirdparty/minhook/posix/minhook_posix_compat.h"

typedef uintp		DWORD_PTR;	// same type as HMODULE here, like on Windows
typedef int			LONG;		// 32 bits, as on Windows

// One calling convention on x86-64 System V
#ifndef __fastcall
#define __fastcall
#endif
#ifndef __thiscall
#define __thiscall
#endif

#define PAGE_NOACCESS			0x01
#define PAGE_READONLY			0x02
#define PAGE_READWRITE			0x04
#define PAGE_EXECUTE			0x10
#define PAGE_EXECUTE_READ		0x20
#define PAGE_EXECUTE_READWRITE	0x40

// "engine.dll" -> the loaded engine.so (or libengine.so / engine_client.so).
// Returns its load address, or 0 if no such library is loaded.
HMODULE GetModuleHandleA( const char *pszModuleName );
#ifndef GetModuleHandle
#define GetModuleHandle GetModuleHandleA
#endif

// Changes the protection of the pages covering [pAddress, pAddress + nSize).
// *pOldProtect gets the previous protection of the first page.
BOOL VirtualProtect( void *pAddress, size_t nSize, DWORD nNewProtect, DWORD *pOldProtect );
BOOL FlushInstructionCache( HANDLE hProcess, const void *pAddress, size_t nSize );
HANDLE GetCurrentProcess();

// The executable parts of a loaded module (its PF_X PT_LOAD segments). Returns how many were written to pRanges.
struct SrcboxCodeRange_t
{
	unsigned char *m_pStart;
	size_t m_nSize;
};
int Srcbox_GetModuleCodeRanges( HMODULE hModule, SrcboxCodeRange_t *pRanges, int nMaxRanges );


#endif // !_WIN32

#endif // SRCBOX_WINSHIM_H
