//========= Srcbox ============================================================//
//
// Purpose: The Win32 file API subset bsp_compat.cpp's redirect and
//          gma_mount.cpp's addon mount are written against, for Linux.
//
// On Windows this header does nothing (they include <windows.h>). On Linux it
// declares the same names, implemented in engine/srcbox_win32file_posix.cpp on
// top of POSIX, so that code compiles and runs unchanged there:
//  - paths are Windows-shaped inside: GetFullPathNameW turns "/a/b" into
//    "\a\b", and every call that touches the disk turns '\' back into '/'
//  - the disk is matched case-insensitively, like on Windows: the redirect
//    lowercases the paths it keeps, and Linux has e.g. "Steam" and "GarrysMod"
//  - HANDLEs are heap objects holding an fd (files) or a listing (finds)
//  - wide strings are UTF-32 (wchar_t is 4 bytes here); the multibyte side is UTF-8
//
// Include it after the tier0 headers: tier0/platform.h maps a few of these
// names to the wrong POSIX calls (_wcsicmp -> wcscmp, swprintf_s -> swprintf),
// and this header replaces those.
//
//=============================================================================//

#ifndef SRCBOX_WIN32FILE_H
#define SRCBOX_WIN32FILE_H

#ifndef _WIN32

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <wchar.h>
#include <pthread.h>
#include "tier0/platform.h"		// HANDLE, DWORD, MAX_PATH
#include "../thirdparty/minhook/posix/minhook_posix_compat.h"	// BOOL, BYTE, UINT8.., LPVOID, LPCSTR, LPCWSTR, WINAPI

#undef _wcsicmp
#undef wcsicmp
#undef swprintf_s

//-----------------------------------------------------------------------------
// Types
//-----------------------------------------------------------------------------
typedef int32_t				LONG;
typedef LONG *				PLONG;
typedef DWORD *				LPDWORD;
typedef uint64_t			ULONGLONG;
typedef void *				PVOID;
typedef void *				LPSECURITY_ATTRIBUTES;
typedef wchar_t				WCHAR;

typedef union _LARGE_INTEGER
{
	struct
	{
		DWORD LowPart;
		LONG HighPart;
	};
	int64_t QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef struct _FILETIME
{
	DWORD dwLowDateTime;
	DWORD dwHighDateTime;
} FILETIME, *PFILETIME;

typedef struct _WIN32_FILE_ATTRIBUTE_DATA
{
	DWORD		dwFileAttributes;
	FILETIME	ftCreationTime;
	FILETIME	ftLastAccessTime;
	FILETIME	ftLastWriteTime;
	DWORD		nFileSizeHigh;
	DWORD		nFileSizeLow;
} WIN32_FILE_ATTRIBUTE_DATA;

typedef struct _WIN32_FIND_DATAW
{
	DWORD		dwFileAttributes;
	FILETIME	ftCreationTime;
	FILETIME	ftLastAccessTime;
	FILETIME	ftLastWriteTime;
	DWORD		nFileSizeHigh;
	DWORD		nFileSizeLow;
	DWORD		dwReserved0;
	DWORD		dwReserved1;
	wchar_t		cFileName[MAX_PATH];
	wchar_t		cAlternateFileName[14];
} WIN32_FIND_DATAW, *LPWIN32_FIND_DATAW;

typedef struct _WIN32_FIND_DATAA
{
	DWORD		dwFileAttributes;
	FILETIME	ftCreationTime;
	FILETIME	ftLastAccessTime;
	FILETIME	ftLastWriteTime;
	DWORD		nFileSizeHigh;
	DWORD		nFileSizeLow;
	DWORD		dwReserved0;
	DWORD		dwReserved1;
	char		cFileName[MAX_PATH];
	char		cAlternateFileName[14];
} WIN32_FIND_DATAA, *LPWIN32_FIND_DATAA;

typedef struct _BY_HANDLE_FILE_INFORMATION
{
	DWORD		dwFileAttributes;
	FILETIME	ftCreationTime;
	FILETIME	ftLastAccessTime;
	FILETIME	ftLastWriteTime;
	DWORD		dwVolumeSerialNumber;
	DWORD		nFileSizeHigh;
	DWORD		nFileSizeLow;
	DWORD		nNumberOfLinks;
	DWORD		nFileIndexHigh;
	DWORD		nFileIndexLow;
} BY_HANDLE_FILE_INFORMATION, *LPBY_HANDLE_FILE_INFORMATION;

typedef struct _OVERLAPPED
{
	ULONG_PTR	Internal;
	ULONG_PTR	InternalHigh;
	DWORD		Offset;
	DWORD		OffsetHigh;
	HANDLE		hEvent;
} OVERLAPPED, *LPOVERLAPPED;

typedef struct _FILE_STANDARD_INFO
{
	LARGE_INTEGER	AllocationSize;
	LARGE_INTEGER	EndOfFile;
	DWORD			NumberOfLinks;
	BOOL			DeletePending;
	BOOL			Directory;
} FILE_STANDARD_INFO;

typedef enum _GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard, GetFileExMaxInfoLevel } GET_FILEEX_INFO_LEVELS;
typedef enum _FINDEX_INFO_LEVELS { FindExInfoStandard, FindExInfoBasic, FindExInfoMaxInfoLevel } FINDEX_INFO_LEVELS;
typedef enum _FINDEX_SEARCH_OPS { FindExSearchNameMatch, FindExSearchLimitToDirectories, FindExSearchLimitToDevices } FINDEX_SEARCH_OPS;
typedef enum _FILE_INFO_BY_HANDLE_CLASS { FileBasicInfo, FileStandardInfo } FILE_INFO_BY_HANDLE_CLASS;

// A slim reader/writer lock
typedef pthread_rwlock_t	SRWLOCK;
#define SRWLOCK_INIT		PTHREAD_RWLOCK_INITIALIZER

//-----------------------------------------------------------------------------
// Constants
//-----------------------------------------------------------------------------
#ifndef INVALID_HANDLE_VALUE
#define INVALID_HANDLE_VALUE		( (HANDLE)(intptr_t)-1 )
#endif
#define INVALID_FILE_ATTRIBUTES		( (DWORD)-1 )
#define INVALID_SET_FILE_POINTER	( (DWORD)-1 )
#define INVALID_FILE_SIZE			( (DWORD)0xFFFFFFFF )

#define GENERIC_READ				0x80000000
#define GENERIC_WRITE				0x40000000
#define GENERIC_ALL					0x10000000
#define FILE_READ_DATA				0x0001
#define FILE_WRITE_DATA				0x0002
#define FILE_APPEND_DATA			0x0004

#define FILE_SHARE_READ				0x00000001
#define FILE_SHARE_WRITE			0x00000002
#define FILE_SHARE_DELETE			0x00000004

#define CREATE_NEW					1
#define CREATE_ALWAYS				2
#define OPEN_EXISTING				3
#define OPEN_ALWAYS					4
#define TRUNCATE_EXISTING			5

#define FILE_ATTRIBUTE_READONLY		0x00000001
#define FILE_ATTRIBUTE_DIRECTORY	0x00000010
#define FILE_ATTRIBUTE_ARCHIVE		0x00000020
#define FILE_ATTRIBUTE_NORMAL		0x00000080

#define FILE_FLAG_WRITE_THROUGH		0x80000000
#define FILE_FLAG_OVERLAPPED		0x40000000
#define FILE_FLAG_NO_BUFFERING		0x20000000
#define FILE_FLAG_RANDOM_ACCESS		0x10000000
#define FILE_FLAG_SEQUENTIAL_SCAN	0x08000000
#define FILE_FLAG_DELETE_ON_CLOSE	0x04000000
#define FILE_FLAG_BACKUP_SEMANTICS	0x02000000

#define FILE_BEGIN					0
#define FILE_CURRENT				1
#define FILE_END					2

#define FILE_TYPE_UNKNOWN			0
#define FILE_TYPE_DISK				1
#define FILE_NAME_NORMALIZED		0
#define VOLUME_NAME_DOS				0
#define MOVEFILE_REPLACE_EXISTING	0x00000001

#define CP_ACP						0
#define CP_UTF8						65001

#ifndef NO_ERROR
#define NO_ERROR					0
#endif
#define ERROR_SUCCESS				0
#define ERROR_FILE_NOT_FOUND		2
#define ERROR_PATH_NOT_FOUND		3
#define ERROR_ACCESS_DENIED			5
#define ERROR_INVALID_HANDLE		6
#define ERROR_NOT_ENOUGH_MEMORY		8
#define ERROR_NO_MORE_FILES			18
#define ERROR_READ_FAULT			30
#define ERROR_HANDLE_EOF			38
#define ERROR_FILE_EXISTS			80
#define ERROR_INVALID_PARAMETER		87
#define ERROR_NEGATIVE_SEEK			131
#define ERROR_ALREADY_EXISTS		183

#ifndef _TRUNCATE
#define _TRUNCATE					( (size_t)-1 )
#endif

//-----------------------------------------------------------------------------
// Files
//-----------------------------------------------------------------------------
HANDLE	CreateFileW( LPCWSTR pszPath, DWORD nAccess, DWORD nShare, LPSECURITY_ATTRIBUTES pSecurity, DWORD nDisposition, DWORD nFlagsAndAttributes, HANDLE hTemplate );
HANDLE	CreateFileA( LPCSTR pszPath, DWORD nAccess, DWORD nShare, LPSECURITY_ATTRIBUTES pSecurity, DWORD nDisposition, DWORD nFlagsAndAttributes, HANDLE hTemplate );
BOOL	ReadFile( HANDLE hFile, LPVOID pBuffer, DWORD nToRead, LPDWORD pnRead, LPOVERLAPPED pOverlapped );
BOOL	WriteFile( HANDLE hFile, LPCVOID pBuffer, DWORD nToWrite, LPDWORD pnWritten, LPOVERLAPPED pOverlapped );
DWORD	SetFilePointer( HANDLE hFile, LONG nDistance, PLONG pnDistanceHigh, DWORD nMethod );
BOOL	SetFilePointerEx( HANDLE hFile, LARGE_INTEGER nDistance, PLARGE_INTEGER pnNewPos, DWORD nMethod );
DWORD	GetFileSize( HANDLE hFile, LPDWORD pnSizeHigh );
BOOL	GetFileSizeEx( HANDLE hFile, PLARGE_INTEGER pnSize );
BOOL	GetFileInformationByHandle( HANDLE hFile, LPBY_HANDLE_FILE_INFORMATION pInfo );
BOOL	GetFileInformationByHandleEx( HANDLE hFile, FILE_INFO_BY_HANDLE_CLASS nClass, LPVOID pInfo, DWORD nSize );
DWORD	GetFileType( HANDLE hFile );
DWORD	GetFinalPathNameByHandleW( HANDLE hFile, wchar_t *pszOut, DWORD nSize, DWORD nFlags );
BOOL	CloseHandle( HANDLE hObject );
BOOL	SetEvent( HANDLE hEvent );

// The fd behind a file HANDLE from CreateFile (-1 if it isn't one)
int		Srcbox_HandleToFD( HANDLE hFile );

DWORD	GetFileAttributesW( LPCWSTR pszPath );
DWORD	GetFileAttributesA( LPCSTR pszPath );
BOOL	GetFileAttributesExW( LPCWSTR pszPath, GET_FILEEX_INFO_LEVELS nLevel, LPVOID pInfo );
BOOL	GetFileAttributesExA( LPCSTR pszPath, GET_FILEEX_INFO_LEVELS nLevel, LPVOID pInfo );

HANDLE	FindFirstFileW( LPCWSTR pszPattern, LPWIN32_FIND_DATAW pData );
HANDLE	FindFirstFileA( LPCSTR pszPattern, LPWIN32_FIND_DATAA pData );
HANDLE	FindFirstFileExW( LPCWSTR pszPattern, FINDEX_INFO_LEVELS nLevel, LPVOID pData, FINDEX_SEARCH_OPS nSearchOp, LPVOID pFilter, DWORD nFlags );
BOOL	FindNextFileW( HANDLE hFind, LPWIN32_FIND_DATAW pData );
BOOL	FindNextFileA( HANDLE hFind, LPWIN32_FIND_DATAA pData );
BOOL	FindClose( HANDLE hFind );

BOOL	CreateDirectoryW( LPCWSTR pszPath, LPSECURITY_ATTRIBUTES pSecurity );
BOOL	DeleteFileW( LPCWSTR pszPath );
BOOL	MoveFileExW( LPCWSTR pszFrom, LPCWSTR pszTo, DWORD nFlags );
DWORD	GetFullPathNameW( LPCWSTR pszPath, DWORD nSize, wchar_t *pszOut, wchar_t **ppFilePart );

LONG	CompareFileTime( const FILETIME *pA, const FILETIME *pB );

// The native path for a Windows-shaped one ( '\' -> '/' ), matched case-insensitively
// against the disk the way the calls above do. Returns false if nothing matched
// ( szOut still gets the path with '/' ).
bool	Srcbox_ResolvePathW( LPCWSTR pszPath, char *szOut, size_t nOutSize );
bool	Srcbox_ResolvePathA( const char *pszPath, char *szOut, size_t nOutSize );

// Points every import of pszSymbol in the loaded module pszModule ( "engine.so" )
// at pReplacement, by rewriting its GOT slots; *ppOriginal gets what the first
// slot held. With pExpected set, only slots holding that change ( to put an
// import back: pReplacement = the original, pExpected = the hook ). Returns how
// many slots changed.
// The game DLLs are linked with -Wl,--wrap for fopen, open, stat, opendir, ...
// ( tier0's pathmatch ), whose real calls go through libtier0.so's imports: never
// patch libtier0.so, or a hook calling fopen would come back into itself.
int		Srcbox_PatchImport( const char *pszModule, const char *pszSymbol, void *pReplacement, void **ppOriginal = NULL, void *pExpected = NULL );

//-----------------------------------------------------------------------------
// Errors, process, environment, threads
//-----------------------------------------------------------------------------
DWORD	GetLastError();
void	SetLastError( DWORD nError );
DWORD	Srcbox_ErrnoToWin32( int nErrno );
int		Srcbox_Win32ToErrno( DWORD nError );

DWORD	GetCurrentProcessId();
DWORD	GetEnvironmentVariableA( LPCSTR pszName, char *pszBuffer, DWORD nSize );
BOOL	SetEnvironmentVariableA( LPCSTR pszName, LPCSTR pszValue );

DWORD	GetCurrentThreadId();

inline void AcquireSRWLockShared( SRWLOCK *pLock )		{ pthread_rwlock_rdlock( pLock ); }
inline void ReleaseSRWLockShared( SRWLOCK *pLock )		{ pthread_rwlock_unlock( pLock ); }
inline void AcquireSRWLockExclusive( SRWLOCK *pLock )	{ pthread_rwlock_wrlock( pLock ); }
inline void ReleaseSRWLockExclusive( SRWLOCK *pLock )	{ pthread_rwlock_unlock( pLock ); }

inline LONG InterlockedIncrement( volatile LONG *p )	{ return __sync_add_and_fetch( p, 1 ); }
inline LONG InterlockedDecrement( volatile LONG *p )	{ return __sync_sub_and_fetch( p, 1 ); }
inline PVOID InterlockedCompareExchangePointer( PVOID volatile *p, PVOID pExchange, PVOID pComparand )
{
	return __sync_val_compare_and_swap( p, pComparand, pExchange );
}

//-----------------------------------------------------------------------------
// Strings
//-----------------------------------------------------------------------------
int		MultiByteToWideChar( UINT nCodePage, DWORD nFlags, const char *pszIn, int nIn, wchar_t *pszOut, int nOut );
int		WideCharToMultiByte( UINT nCodePage, DWORD nFlags, const wchar_t *pszIn, int nIn, char *pszOut, int nOut, const char *pszDefault, BOOL *pbUsedDefault );

int		_wcsicmp( const wchar_t *a, const wchar_t *b );
int		_wcsnicmp( const wchar_t *a, const wchar_t *b, size_t n );
int		wcsncpy_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc, size_t nCount );
int		wcscpy_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc );
int		wcsncat_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc, size_t nCount );
int		wcscat_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc );
int		_wcslwr_s( wchar_t *psz, size_t nSize );
// Windows' wide printf: "%s" is a wide string, as in MSVC
int		Srcbox_vswprintf_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszFormat, va_list args );
int		swprintf_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszFormat, ... );
int		_vsnprintf_s( char *pszDest, size_t nDestSize, size_t nCount, const char *pszFormat, va_list args );
unsigned long long _strtoui64( const char *psz, char **ppEnd, int nBase );

// libc's malloc, for memory a libc caller frees ( realpath, scandir ): memdbgon.h
// turns malloc into the engine allocator in files that include it
void	*Srcbox_LibcMalloc( size_t nSize );

template < size_t N > inline int wcsncpy_s( wchar_t ( &szDest )[N], const wchar_t *pszSrc, size_t nCount )	{ return wcsncpy_s( szDest, N, pszSrc, nCount ); }
template < size_t N > inline int wcscpy_s( wchar_t ( &szDest )[N], const wchar_t *pszSrc )					{ return wcscpy_s( szDest, N, pszSrc ); }
template < size_t N > inline int wcscat_s( wchar_t ( &szDest )[N], const wchar_t *pszSrc )					{ return wcscat_s( szDest, N, pszSrc ); }
template < size_t N > inline int wcsncat_s( wchar_t ( &szDest )[N], const wchar_t *pszSrc, size_t nCount )	{ return wcsncat_s( szDest, N, pszSrc, nCount ); }
template < size_t N > inline int _wcslwr_s( wchar_t ( &szDest )[N] )										{ return _wcslwr_s( szDest, N ); }
template < size_t N > inline int swprintf_s( wchar_t ( &szDest )[N], const wchar_t *pszFormat, ... )
{
	va_list args;
	va_start( args, pszFormat );
	int n = Srcbox_vswprintf_s( szDest, N, pszFormat, args );
	va_end( args );
	return n;
}

#endif // !_WIN32

#endif // SRCBOX_WIN32FILE_H
