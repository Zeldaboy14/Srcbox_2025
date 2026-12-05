//========= Srcbox ============================================================//
//
// Purpose: The Windows types MinHook's API and core (trampoline.c, hde) use,
//          for the Linux port. Only the handful MinHook needs; every typedef
//          matches the one tier0/platform.h and tier0/basetypes.h make on POSIX,
//          so this can be included before or after them.
//
//=============================================================================//

#ifndef MINHOOK_POSIX_COMPAT_H
#define MINHOOK_POSIX_COMPAT_H

#ifdef _WIN32
#error "minhook_posix_compat.h is for non-Windows builds only"
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#ifndef VOID
#define VOID void
#endif

#ifndef WINAPI
#define WINAPI
#endif

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

typedef int				BOOL;
typedef unsigned char	BYTE;
typedef unsigned int	DWORD;
typedef unsigned int	UINT;
typedef int8_t			INT8;
typedef uint8_t			UINT8;
typedef uint16_t		UINT16;
typedef int32_t			INT32;
typedef uint32_t		UINT32;
typedef uint64_t		UINT64;
typedef UINT32 *		PUINT32;
typedef uintptr_t		ULONG_PTR;
typedef void *			LPVOID;
typedef const void *	LPCVOID;
typedef BYTE *			LPBYTE;
typedef const char *	LPCSTR;
typedef const wchar_t *	LPCWSTR;

#endif // MINHOOK_POSIX_COMPAT_H
