//========= Srcbox ============================================================//
//
// Purpose: The Win32 file API subset declared in public/srcbox_win32file.h,
//          on top of POSIX, for bsp_compat.cpp and gma_mount.cpp on Linux.
//          Built only on POSIX (engine_patches_base.vpc).
//
// Also the GOT patching the Linux file redirect installs its hooks with
// ( Srcbox_PatchImport, see srcbox_winshim.h ).
//
//=============================================================================//

#ifndef _WIN32

#include "tier0/platform.h"
#include "srcbox_win32file.h"
#include "srcbox_winshim.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <dlfcn.h>
#include <link.h>
#include <elf.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wctype.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/syscall.h>
#include <mutex>
#include <string>
#include <vector>
#include <unordered_map>

//-----------------------------------------------------------------------------
// Errors
//-----------------------------------------------------------------------------
static thread_local DWORD t_nLastError = 0;

DWORD GetLastError()			{ return t_nLastError; }
void SetLastError( DWORD n )	{ t_nLastError = n; }

DWORD Srcbox_ErrnoToWin32( int nErrno )
{
	switch ( nErrno )
	{
	case 0:			return ERROR_SUCCESS;
	case ENOENT:	return ERROR_FILE_NOT_FOUND;
	case ENOTDIR:	return ERROR_PATH_NOT_FOUND;
	case EACCES:
	case EPERM:
	case EROFS:
	case EISDIR:	return ERROR_ACCESS_DENIED;
	case EBADF:		return ERROR_INVALID_HANDLE;
	case ENOMEM:	return ERROR_NOT_ENOUGH_MEMORY;
	case EEXIST:	return ERROR_ALREADY_EXISTS;
	case EINVAL:	return ERROR_INVALID_PARAMETER;
	case EIO:		return ERROR_READ_FAULT;
	}
	return ERROR_ACCESS_DENIED;
}

int Srcbox_Win32ToErrno( DWORD nError )
{
	switch ( nError )
	{
	case ERROR_SUCCESS:				return 0;
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
	case ERROR_NO_MORE_FILES:		return ENOENT;
	case ERROR_ACCESS_DENIED:		return EACCES;
	case ERROR_INVALID_HANDLE:		return EBADF;
	case ERROR_NOT_ENOUGH_MEMORY:	return ENOMEM;
	case ERROR_FILE_EXISTS:
	case ERROR_ALREADY_EXISTS:		return EEXIST;
	case ERROR_INVALID_PARAMETER:
	case ERROR_NEGATIVE_SEEK:		return EINVAL;
	}
	return EIO;
}

static void SetErrorFromErrno()
{
	SetLastError( Srcbox_ErrnoToWin32( errno ) );
}

//-----------------------------------------------------------------------------
// Strings: wide is UTF-32, multibyte is UTF-8 ( CP_ACP too )
//-----------------------------------------------------------------------------
int MultiByteToWideChar( UINT, DWORD, const char *pszIn, int nIn, wchar_t *pszOut, int nOut )
{
	if ( !pszIn )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return 0;
	}
	const unsigned char *p = (const unsigned char *)pszIn;
	const unsigned char *pEnd = ( nIn < 0 ) ? NULL : p + nIn;
	int nCount = 0;
	for ( ;; )
	{
		if ( pEnd ? ( p >= pEnd ) : false )
			break;
		unsigned int c = *p;
		int nExtra = 0;
		if ( c < 0x80 )			nExtra = 0;
		else if ( c >= 0xF0 )	{ c &= 0x07; nExtra = 3; }
		else if ( c >= 0xE0 )	{ c &= 0x0F; nExtra = 2; }
		else if ( c >= 0xC0 )	{ c &= 0x1F; nExtra = 1; }
		else					{ c = 0xFFFD; }
		p++;
		for ( int i = 0; i < nExtra; i++ )
		{
			if ( ( pEnd && p >= pEnd ) || ( *p & 0xC0 ) != 0x80 )
			{
				c = 0xFFFD;
				break;
			}
			c = ( c << 6 ) | ( *p++ & 0x3F );
		}
		if ( pszOut && nOut > 0 )
		{
			if ( nCount >= nOut )
			{
				SetLastError( 122 /* ERROR_INSUFFICIENT_BUFFER */ );
				return 0;
			}
			pszOut[nCount] = (wchar_t)c;
		}
		nCount++;
		if ( !pEnd && c == 0 )
			break;
	}
	return nCount;
}

int WideCharToMultiByte( UINT, DWORD, const wchar_t *pszIn, int nIn, char *pszOut, int nOut, const char *, BOOL *pbUsedDefault )
{
	if ( pbUsedDefault )
		*pbUsedDefault = FALSE;
	if ( !pszIn )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return 0;
	}
	int nCount = 0;
	for ( int i = 0; nIn < 0 || i < nIn; i++ )
	{
		unsigned int c = (unsigned int)pszIn[i];
		unsigned char buf[4];
		int n;
		if ( c < 0x80 )			{ buf[0] = (unsigned char)c; n = 1; }
		else if ( c < 0x800 )	{ buf[0] = 0xC0 | ( c >> 6 ); buf[1] = 0x80 | ( c & 0x3F ); n = 2; }
		else if ( c < 0x10000 )	{ buf[0] = 0xE0 | ( c >> 12 ); buf[1] = 0x80 | ( ( c >> 6 ) & 0x3F ); buf[2] = 0x80 | ( c & 0x3F ); n = 3; }
		else if ( c < 0x110000 ){ buf[0] = 0xF0 | ( c >> 18 ); buf[1] = 0x80 | ( ( c >> 12 ) & 0x3F ); buf[2] = 0x80 | ( ( c >> 6 ) & 0x3F ); buf[3] = 0x80 | ( c & 0x3F ); n = 4; }
		else					{ buf[0] = '?'; n = 1; if ( pbUsedDefault ) *pbUsedDefault = TRUE; }
		if ( pszOut && nOut > 0 )
		{
			if ( nCount + n > nOut )
			{
				SetLastError( 122 /* ERROR_INSUFFICIENT_BUFFER */ );
				return 0;
			}
			memcpy( pszOut + nCount, buf, n );
		}
		nCount += n;
		if ( nIn < 0 && c == 0 )
			break;
	}
	return nCount;
}

static std::string WideToUTF8( const wchar_t *psz )
{
	std::string out;
	if ( !psz )
		return out;
	int n = WideCharToMultiByte( CP_UTF8, 0, psz, -1, NULL, 0, NULL, NULL );
	if ( n <= 0 )
		return out;
	out.resize( n );
	WideCharToMultiByte( CP_UTF8, 0, psz, -1, &out[0], n, NULL, NULL );
	out.resize( n - 1 );
	return out;
}

static std::wstring UTF8ToWide( const char *psz )
{
	std::wstring out;
	if ( !psz )
		return out;
	int n = MultiByteToWideChar( CP_UTF8, 0, psz, -1, NULL, 0 );
	if ( n <= 0 )
		return out;
	out.resize( n );
	MultiByteToWideChar( CP_UTF8, 0, psz, -1, &out[0], n );
	out.resize( n - 1 );
	return out;
}

int _wcsicmp( const wchar_t *a, const wchar_t *b )
{
	for ( ;; a++, b++ )
	{
		const wint_t ca = towlower( *a ), cb = towlower( *b );
		if ( ca != cb )
			return ca < cb ? -1 : 1;
		if ( !ca )
			return 0;
	}
}

int _wcsnicmp( const wchar_t *a, const wchar_t *b, size_t n )
{
	for ( ; n; n--, a++, b++ )
	{
		const wint_t ca = towlower( *a ), cb = towlower( *b );
		if ( ca != cb )
			return ca < cb ? -1 : 1;
		if ( !ca )
			return 0;
	}
	return 0;
}

int wcsncpy_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc, size_t nCount )
{
	if ( !pszDest || !nDestSize )
		return EINVAL;
	if ( !pszSrc )
	{
		pszDest[0] = 0;
		return EINVAL;
	}
	size_t n = wcslen( pszSrc );
	if ( nCount != _TRUNCATE && n > nCount )
		n = nCount;
	int nResult = 0;
	if ( n >= nDestSize )
	{
		n = nDestSize - 1;
		nResult = ( nCount == _TRUNCATE ) ? 80 /* STRUNCATE */ : ERANGE;
	}
	wmemcpy( pszDest, pszSrc, n );
	pszDest[n] = 0;
	return nResult;
}

int wcscpy_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc )
{
	return wcsncpy_s( pszDest, nDestSize, pszSrc, _TRUNCATE );
}

int wcsncat_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc, size_t nCount )
{
	if ( !pszDest || !nDestSize )
		return EINVAL;
	size_t nLen = wcsnlen( pszDest, nDestSize );
	if ( nLen >= nDestSize )
		return EINVAL;
	return wcsncpy_s( pszDest + nLen, nDestSize - nLen, pszSrc, nCount );
}

int wcscat_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszSrc )
{
	return wcsncat_s( pszDest, nDestSize, pszSrc, _TRUNCATE );
}

int _wcslwr_s( wchar_t *psz, size_t nSize )
{
	if ( !psz )
		return EINVAL;
	for ( size_t i = 0; i < nSize && psz[i]; i++ )
		psz[i] = (wchar_t)towlower( psz[i] );
	return 0;
}

// MSVC's wide printf reads "%s" / "%c" as wide and "%S" / "%C" as narrow; glibc's
// wants "%ls" / "%lc" for wide and "%s" / "%c" for narrow
int Srcbox_vswprintf_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszFormat, va_list args )
{
	if ( !pszDest || !nDestSize || !pszFormat )
		return -1;

	std::wstring fmt;
	fmt.reserve( wcslen( pszFormat ) + 8 );
	for ( const wchar_t *p = pszFormat; *p; p++ )
	{
		fmt += *p;
		if ( *p != L'%' )
			continue;
		p++;
		if ( *p == L'%' )
		{
			fmt += *p;
			continue;
		}
		// flags, width, precision
		while ( *p && wcschr( L"-+ #0123456789.*", *p ) )
			fmt += *p++;
		bool bSize = false;
		while ( *p && wcschr( L"hlLqjztI", *p ) )
		{
			bSize = true;
			fmt += *p++;
		}
		if ( !*p )
			break;
		if ( !bSize && ( *p == L's' || *p == L'c' ) )
			fmt += L'l';
		else if ( !bSize && *p == L'S' )
		{
			fmt += L's';
			continue;
		}
		else if ( !bSize && *p == L'C' )
		{
			fmt += L'c';
			continue;
		}
		fmt += *p;
	}

	int n = vswprintf( pszDest, nDestSize, fmt.c_str(), args );
	if ( n < 0 )
	{
		pszDest[nDestSize - 1] = 0;
		return -1;
	}
	return n;
}

int swprintf_s( wchar_t *pszDest, size_t nDestSize, const wchar_t *pszFormat, ... )
{
	va_list args;
	va_start( args, pszFormat );
	int n = Srcbox_vswprintf_s( pszDest, nDestSize, pszFormat, args );
	va_end( args );
	return n;
}

int _vsnprintf_s( char *pszDest, size_t nDestSize, size_t nCount, const char *pszFormat, va_list args )
{
	if ( !pszDest || !nDestSize )
		return -1;
	size_t nMax = nDestSize;
	if ( nCount != _TRUNCATE && nCount + 1 < nMax )
		nMax = nCount + 1;
	int n = vsnprintf( pszDest, nMax, pszFormat, args );
	if ( n < 0 || (size_t)n >= nMax )
	{
		pszDest[nMax - 1] = 0;
		return -1;
	}
	return n;
}

unsigned long long _strtoui64( const char *psz, char **ppEnd, int nBase )
{
	return strtoull( psz, ppEnd, nBase );
}

void *Srcbox_LibcMalloc( size_t nSize )
{
	return malloc( nSize );
}

//-----------------------------------------------------------------------------
// Process, threads, environment
//-----------------------------------------------------------------------------
DWORD GetCurrentThreadId()
{
	return (DWORD)syscall( SYS_gettid );
}

DWORD GetCurrentProcessId()
{
	return (DWORD)getpid();
}

DWORD GetEnvironmentVariableA( LPCSTR pszName, char *pszBuffer, DWORD nSize )
{
	const char *pszValue = pszName ? getenv( pszName ) : NULL;
	if ( !pszValue )
	{
		SetLastError( 203 /* ERROR_ENVVAR_NOT_FOUND */ );
		return 0;
	}
	const DWORD nLen = (DWORD)strlen( pszValue );
	if ( !pszBuffer || nSize <= nLen )
		return nLen + 1;
	memcpy( pszBuffer, pszValue, nLen + 1 );
	return nLen;
}

BOOL SetEnvironmentVariableA( LPCSTR pszName, LPCSTR pszValue )
{
	if ( !pszName )
		return FALSE;
	return ( pszValue ? setenv( pszName, pszValue, 1 ) : unsetenv( pszName ) ) == 0;
}

//-----------------------------------------------------------------------------
// Paths
//
// Inside, paths are Windows-shaped: "\home\me\steam\..." ( GetFullPathNameW
// makes them that way, and bsp_compat / gma_mount lowercase them ). On the way
// to the disk '\' becomes '/', and each part of the path is matched against the
// disk case-insensitively, like Windows does.
//-----------------------------------------------------------------------------
static std::mutex							s_DirCacheMutex;
static std::unordered_map< std::string, std::string >	s_DirCache;	// lowercased folder path -> its real path

static std::string LowerUTF8( const std::string &str )
{
	std::wstring w = UTF8ToWide( str.c_str() );
	for ( size_t i = 0; i < w.size(); i++ )
		w[i] = (wchar_t)towlower( w[i] );
	return WideToUTF8( w.c_str() );
}

static bool Exists( const std::string &path, bool *pbDir = NULL )
{
	struct stat st;
	if ( stat( path.c_str(), &st ) != 0 )
		return false;
	if ( pbDir )
		*pbDir = S_ISDIR( st.st_mode );
	return true;
}

// The entry of folder strDir matching strName case-insensitively
static bool FindInFolder( const std::string &strDir, const std::string &strName, std::string &strFound )
{
	DIR *pDir = opendir( strDir.empty() ? "/" : strDir.c_str() );
	if ( !pDir )
		return false;
	const std::string lowerName = LowerUTF8( strName );
	bool bFound = false;
	while ( struct dirent *pEnt = readdir( pDir ) )
	{
		if ( !strcasecmp( pEnt->d_name, strName.c_str() ) || LowerUTF8( pEnt->d_name ) == lowerName )
		{
			strFound = pEnt->d_name;
			bFound = true;
			if ( !strcmp( pEnt->d_name, strName.c_str() ) )
				break;	// an exact match wins over another spelling
		}
	}
	closedir( pDir );
	return bFound;
}

// '\' -> '/', and relative paths made absolute
static std::string ToNativeShape( const char *pszPath )
{
	std::string str( pszPath ? pszPath : "" );
	if ( str.size() >= 4 && str[0] == '\\' && str[1] == '\\' && str[2] == '?' && str[3] == '\\' )
		str.erase( 0, 4 );
	for ( size_t i = 0; i < str.size(); i++ )
	{
		if ( str[i] == '\\' )
			str[i] = '/';
	}
	return str;
}

static bool ResolveNative( const char *pszPath, std::string &out )
{
	std::string path = ToNativeShape( pszPath );
	out = path;
	if ( path.empty() )
		return false;
	if ( Exists( path ) )
		return true;

	// walk it a part at a time
	std::string cur;
	size_t nPos = 0;
	if ( path[0] == '/' )
	{
		nPos = 1;
	}
	else
	{
		char szCwd[PATH_MAX];
		if ( !getcwd( szCwd, sizeof( szCwd ) ) )
			return false;
		cur = szCwd;
		if ( cur == "/" )
			cur.clear();
	}

	while ( nPos <= path.size() )
	{
		size_t nSlash = path.find( '/', nPos );
		const bool bLast = ( nSlash == std::string::npos );
		std::string part = path.substr( nPos, bLast ? std::string::npos : nSlash - nPos );
		nPos = bLast ? path.size() + 1 : nSlash + 1;
		if ( part.empty() || part == "." )
			continue;
		if ( part == ".." )
		{
			size_t n = cur.rfind( '/' );
			cur = ( n == std::string::npos ) ? std::string() : cur.substr( 0, n );
			continue;
		}

		std::string next = cur + "/" + part;
		const std::string lowerKey = LowerUTF8( next );
		{
			std::lock_guard< std::mutex > lock( s_DirCacheMutex );
			auto it = s_DirCache.find( lowerKey );
			if ( it != s_DirCache.end() )
			{
				cur = it->second;
				continue;
			}
		}

		bool bDir = false;
		if ( !Exists( next, &bDir ) )
		{
			std::string found;
			if ( !FindInFolder( cur, part, found ) )
			{
				// nothing matches: the rest goes as it is ( a file about to be made )
				out = next;
				if ( !bLast )
					out += "/" + path.substr( nPos );
				return false;
			}
			next = cur + "/" + found;
			Exists( next, &bDir );
		}
		if ( bDir )
		{
			std::lock_guard< std::mutex > lock( s_DirCacheMutex );
			s_DirCache[lowerKey] = next;
		}
		cur = next;
	}
	out = cur.empty() ? "/" : cur;
	return true;
}

bool Srcbox_ResolvePathA( const char *pszPath, char *szOut, size_t nOutSize )
{
	std::string out;
	bool bFound = ResolveNative( pszPath, out );
	if ( szOut && nOutSize )
	{
		snprintf( szOut, nOutSize, "%s", out.c_str() );	// strncpy is banned ( -Dstrncpy=use_Q_strncpy_instead )
	}
	return bFound;
}

bool Srcbox_ResolvePathW( LPCWSTR pszPath, char *szOut, size_t nOutSize )
{
	return Srcbox_ResolvePathA( WideToUTF8( pszPath ).c_str(), szOut, nOutSize );
}

static std::string Resolve( LPCWSTR pszPath )
{
	std::string out;
	ResolveNative( WideToUTF8( pszPath ).c_str(), out );
	return out;
}

DWORD GetFullPathNameW( LPCWSTR pszPath, DWORD nSize, wchar_t *pszOut, wchar_t **ppFilePart )
{
	if ( !pszPath || !pszPath[0] )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return 0;
	}

	std::wstring in( pszPath );
	if ( in.size() >= 4 && in.compare( 0, 4, L"\\\\?\\" ) == 0 )
		in.erase( 0, 4 );
	for ( size_t i = 0; i < in.size(); i++ )
	{
		if ( in[i] == L'/' )
			in[i] = L'\\';
	}
	if ( in[0] != L'\\' )
	{
		char szCwd[PATH_MAX];
		if ( !getcwd( szCwd, sizeof( szCwd ) ) )
		{
			SetErrorFromErrno();
			return 0;
		}
		std::wstring cwd = UTF8ToWide( szCwd );
		for ( size_t i = 0; i < cwd.size(); i++ )
		{
			if ( cwd[i] == L'/' )
				cwd[i] = L'\\';
		}
		in = cwd + L"\\" + in;
	}

	// collapse "\\", "\.\" and "\..\"; a trailing separator stays, like Windows
	const bool bTrailing = in.size() > 1 && in[in.size() - 1] == L'\\';
	std::vector< std::wstring > parts;
	size_t nPos = 0;
	while ( nPos < in.size() )
	{
		size_t nSep = in.find( L'\\', nPos );
		if ( nSep == std::wstring::npos )
			nSep = in.size();
		std::wstring part = in.substr( nPos, nSep - nPos );
		nPos = nSep + 1;
		if ( part.empty() || part == L"." )
			continue;
		if ( part == L".." )
		{
			if ( !parts.empty() )
				parts.pop_back();
			continue;
		}
		parts.push_back( part );
	}
	std::wstring out;
	for ( size_t i = 0; i < parts.size(); i++ )
		out += L"\\" + parts[i];
	if ( out.empty() || bTrailing )
		out += L"\\";

	if ( !pszOut || nSize <= out.size() )
		return (DWORD)out.size() + 1;
	wmemcpy( pszOut, out.c_str(), out.size() + 1 );
	if ( ppFilePart )
	{
		wchar_t *pSlash = wcsrchr( pszOut, L'\\' );
		*ppFilePart = ( pSlash && pSlash[1] ) ? pSlash + 1 : NULL;
	}
	return (DWORD)out.size();
}

//-----------------------------------------------------------------------------
// Handles
//-----------------------------------------------------------------------------
#define SRCBOX_HANDLE_FILE	0x46696C65	// 'File'
#define SRCBOX_HANDLE_FIND	0x46696E64	// 'Find'
#define SRCBOX_HANDLE_DEAD	0xDEADDEAD

struct SrcboxHandle_t
{
	unsigned int	m_nMagic;
	int				m_fd;
	std::vector< WIN32_FIND_DATAW >	m_Finds;
	size_t			m_nNextFind;
};

static SrcboxHandle_t *GetHandle( HANDLE h, unsigned int nMagic )
{
	if ( !h || h == INVALID_HANDLE_VALUE )
		return NULL;
	SrcboxHandle_t *p = (SrcboxHandle_t *)h;
	return ( p->m_nMagic == nMagic ) ? p : NULL;
}

int Srcbox_HandleToFD( HANDLE hFile )
{
	SrcboxHandle_t *p = GetHandle( hFile, SRCBOX_HANDLE_FILE );
	return p ? p->m_fd : -1;
}

static void UnixTimeToFileTime( const struct timespec &ts, FILETIME *pTime )
{
	const unsigned long long n = ( (unsigned long long)ts.tv_sec + 11644473600ULL ) * 10000000ULL + (unsigned long long)ts.tv_nsec / 100;
	pTime->dwLowDateTime = (DWORD)( n & 0xFFFFFFFF );
	pTime->dwHighDateTime = (DWORD)( n >> 32 );
}

static DWORD StatToAttributes( const struct stat &st, const char *pszName )
{
	DWORD n = S_ISDIR( st.st_mode ) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
	if ( !( st.st_mode & ( S_IWUSR | S_IWGRP | S_IWOTH ) ) )
		n |= FILE_ATTRIBUTE_READONLY;
	(void)pszName;
	return n;
}

HANDLE CreateFileW( LPCWSTR pszPath, DWORD nAccess, DWORD, LPSECURITY_ATTRIBUTES, DWORD nDisposition, DWORD nFlagsAndAttributes, HANDLE )
{
	if ( !pszPath )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}

	const std::string path = Resolve( pszPath );
	const bool bRead = ( nAccess & ( GENERIC_READ | GENERIC_ALL | FILE_READ_DATA ) ) != 0;
	const bool bWrite = ( nAccess & ( GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA ) ) != 0;

	struct stat st;
	const bool bExisted = ( stat( path.c_str(), &st ) == 0 );
	if ( bExisted && S_ISDIR( st.st_mode ) && !( nFlagsAndAttributes & FILE_FLAG_BACKUP_SEMANTICS ) )
	{
		SetLastError( ERROR_ACCESS_DENIED );
		return INVALID_HANDLE_VALUE;
	}

	int flags = O_CLOEXEC;
	if ( bWrite )
		flags |= bRead ? O_RDWR : O_WRONLY;
	else
		flags |= O_RDONLY;
	if ( bExisted && S_ISDIR( st.st_mode ) )
		flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;

	switch ( nDisposition )
	{
	case CREATE_NEW:		flags |= O_CREAT | O_EXCL; break;
	case CREATE_ALWAYS:		flags |= O_CREAT | O_TRUNC; break;
	case OPEN_ALWAYS:		flags |= O_CREAT; break;
	case TRUNCATE_EXISTING:	flags |= O_TRUNC; break;
	case OPEN_EXISTING:
	default:				break;
	}

	int fd = open( path.c_str(), flags, 0644 );
	if ( fd < 0 )
	{
		SetErrorFromErrno();
		if ( errno == EEXIST )
			SetLastError( ERROR_FILE_EXISTS );
		return INVALID_HANDLE_VALUE;
	}
	if ( nFlagsAndAttributes & FILE_FLAG_DELETE_ON_CLOSE )
		unlink( path.c_str() );

	SrcboxHandle_t *p = new SrcboxHandle_t;
	p->m_nMagic = SRCBOX_HANDLE_FILE;
	p->m_fd = fd;
	p->m_nNextFind = 0;
	SetLastError( ( bExisted && ( nDisposition == CREATE_ALWAYS || nDisposition == OPEN_ALWAYS ) ) ? ERROR_ALREADY_EXISTS : NO_ERROR );
	return (HANDLE)p;
}

HANDLE CreateFileA( LPCSTR pszPath, DWORD nAccess, DWORD nShare, LPSECURITY_ATTRIBUTES pSecurity, DWORD nDisposition, DWORD nFlagsAndAttributes, HANDLE hTemplate )
{
	if ( !pszPath )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}
	return CreateFileW( UTF8ToWide( pszPath ).c_str(), nAccess, nShare, pSecurity, nDisposition, nFlagsAndAttributes, hTemplate );
}

BOOL ReadFile( HANDLE hFile, LPVOID pBuffer, DWORD nToRead, LPDWORD pnRead, LPOVERLAPPED pOverlapped )
{
	if ( pnRead )
		*pnRead = 0;
	SrcboxHandle_t *p = GetHandle( hFile, SRCBOX_HANDLE_FILE );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}

	unsigned char *pOut = (unsigned char *)pBuffer;
	DWORD nDone = 0;
	off_t nOffset = pOverlapped ? (off_t)( ( (unsigned long long)pOverlapped->OffsetHigh << 32 ) | pOverlapped->Offset ) : 0;
	while ( nDone < nToRead )
	{
		ssize_t n = pOverlapped ? pread( p->m_fd, pOut + nDone, nToRead - nDone, nOffset + nDone ) : read( p->m_fd, pOut + nDone, nToRead - nDone );
		if ( n < 0 )
		{
			if ( errno == EINTR )
				continue;
			SetErrorFromErrno();
			if ( pnRead )
				*pnRead = nDone;
			return FALSE;
		}
		if ( n == 0 )
			break;
		nDone += (DWORD)n;
	}
	if ( pnRead )
		*pnRead = nDone;
	if ( pOverlapped )
	{
		pOverlapped->Internal = 0;
		pOverlapped->InternalHigh = nDone;
		if ( nDone == 0 && nToRead > 0 )
		{
			SetLastError( ERROR_HANDLE_EOF );
			return FALSE;
		}
	}
	SetLastError( NO_ERROR );
	return TRUE;
}

BOOL WriteFile( HANDLE hFile, LPCVOID pBuffer, DWORD nToWrite, LPDWORD pnWritten, LPOVERLAPPED pOverlapped )
{
	if ( pnWritten )
		*pnWritten = 0;
	SrcboxHandle_t *p = GetHandle( hFile, SRCBOX_HANDLE_FILE );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}
	const unsigned char *pIn = (const unsigned char *)pBuffer;
	DWORD nDone = 0;
	off_t nOffset = pOverlapped ? (off_t)( ( (unsigned long long)pOverlapped->OffsetHigh << 32 ) | pOverlapped->Offset ) : 0;
	while ( nDone < nToWrite )
	{
		ssize_t n = pOverlapped ? pwrite( p->m_fd, pIn + nDone, nToWrite - nDone, nOffset + nDone ) : write( p->m_fd, pIn + nDone, nToWrite - nDone );
		if ( n < 0 )
		{
			if ( errno == EINTR )
				continue;
			SetErrorFromErrno();
			if ( pnWritten )
				*pnWritten = nDone;
			return FALSE;
		}
		nDone += (DWORD)n;
	}
	if ( pnWritten )
		*pnWritten = nDone;
	return TRUE;
}

BOOL SetFilePointerEx( HANDLE hFile, LARGE_INTEGER nDistance, PLARGE_INTEGER pnNewPos, DWORD nMethod )
{
	SrcboxHandle_t *p = GetHandle( hFile, SRCBOX_HANDLE_FILE );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}
	const int whence = ( nMethod == FILE_BEGIN ) ? SEEK_SET : ( nMethod == FILE_CURRENT ) ? SEEK_CUR : SEEK_END;
	off_t n = lseek( p->m_fd, (off_t)nDistance.QuadPart, whence );
	if ( n < 0 )
	{
		SetLastError( errno == EINVAL ? ERROR_NEGATIVE_SEEK : Srcbox_ErrnoToWin32( errno ) );
		return FALSE;
	}
	if ( pnNewPos )
		pnNewPos->QuadPart = n;
	return TRUE;
}

DWORD SetFilePointer( HANDLE hFile, LONG nDistance, PLONG pnDistanceHigh, DWORD nMethod )
{
	LARGE_INTEGER dist, pos;
	dist.QuadPart = pnDistanceHigh ? (int64_t)( ( (uint64_t)(uint32_t)*pnDistanceHigh << 32 ) | (uint32_t)nDistance ) : (int64_t)nDistance;
	if ( !SetFilePointerEx( hFile, dist, &pos, nMethod ) )
		return INVALID_SET_FILE_POINTER;
	if ( pnDistanceHigh )
		*pnDistanceHigh = (LONG)( pos.QuadPart >> 32 );
	SetLastError( NO_ERROR );
	return (DWORD)( pos.QuadPart & 0xFFFFFFFF );
}

static bool FStat( HANDLE hFile, struct stat *pSt )
{
	SrcboxHandle_t *p = GetHandle( hFile, SRCBOX_HANDLE_FILE );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return false;
	}
	if ( fstat( p->m_fd, pSt ) != 0 )
	{
		SetErrorFromErrno();
		return false;
	}
	return true;
}

DWORD GetFileSize( HANDLE hFile, LPDWORD pnSizeHigh )
{
	struct stat st;
	if ( !FStat( hFile, &st ) )
		return INVALID_FILE_SIZE;
	if ( pnSizeHigh )
		*pnSizeHigh = (DWORD)( (uint64_t)st.st_size >> 32 );
	SetLastError( NO_ERROR );
	return (DWORD)( st.st_size & 0xFFFFFFFF );
}

BOOL GetFileSizeEx( HANDLE hFile, PLARGE_INTEGER pnSize )
{
	struct stat st;
	if ( !FStat( hFile, &st ) )
		return FALSE;
	pnSize->QuadPart = st.st_size;
	return TRUE;
}

BOOL GetFileInformationByHandle( HANDLE hFile, LPBY_HANDLE_FILE_INFORMATION pInfo )
{
	struct stat st;
	if ( !pInfo || !FStat( hFile, &st ) )
		return FALSE;
	memset( pInfo, 0, sizeof( *pInfo ) );
	pInfo->dwFileAttributes = StatToAttributes( st, NULL );
	UnixTimeToFileTime( st.st_ctim, &pInfo->ftCreationTime );
	UnixTimeToFileTime( st.st_atim, &pInfo->ftLastAccessTime );
	UnixTimeToFileTime( st.st_mtim, &pInfo->ftLastWriteTime );
	pInfo->dwVolumeSerialNumber = (DWORD)st.st_dev;
	pInfo->nFileSizeHigh = (DWORD)( (uint64_t)st.st_size >> 32 );
	pInfo->nFileSizeLow = (DWORD)( st.st_size & 0xFFFFFFFF );
	pInfo->nNumberOfLinks = (DWORD)st.st_nlink;
	pInfo->nFileIndexHigh = (DWORD)( (uint64_t)st.st_ino >> 32 );
	pInfo->nFileIndexLow = (DWORD)( st.st_ino & 0xFFFFFFFF );
	return TRUE;
}

BOOL GetFileInformationByHandleEx( HANDLE hFile, FILE_INFO_BY_HANDLE_CLASS nClass, LPVOID pInfo, DWORD nSize )
{
	struct stat st;
	if ( nClass != FileStandardInfo || !pInfo || nSize < sizeof( FILE_STANDARD_INFO ) )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	if ( !FStat( hFile, &st ) )
		return FALSE;
	FILE_STANDARD_INFO *p = (FILE_STANDARD_INFO *)pInfo;
	memset( p, 0, sizeof( *p ) );
	p->AllocationSize.QuadPart = (int64_t)st.st_blocks * 512;
	p->EndOfFile.QuadPart = st.st_size;
	p->NumberOfLinks = (DWORD)st.st_nlink;
	p->Directory = S_ISDIR( st.st_mode ) ? TRUE : FALSE;
	return TRUE;
}

DWORD GetFileType( HANDLE hFile )
{
	struct stat st;
	if ( !FStat( hFile, &st ) )
		return FILE_TYPE_UNKNOWN;
	return S_ISREG( st.st_mode ) || S_ISDIR( st.st_mode ) ? FILE_TYPE_DISK : FILE_TYPE_UNKNOWN;
}

DWORD GetFinalPathNameByHandleW( HANDLE hFile, wchar_t *pszOut, DWORD nSize, DWORD )
{
	SrcboxHandle_t *p = GetHandle( hFile, SRCBOX_HANDLE_FILE );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return 0;
	}
	char szLink[64], szPath[PATH_MAX];
	snprintf( szLink, sizeof( szLink ), "/proc/self/fd/%d", p->m_fd );
	ssize_t n = readlink( szLink, szPath, sizeof( szPath ) - 1 );
	if ( n <= 0 )
	{
		SetErrorFromErrno();
		return 0;
	}
	szPath[n] = 0;
	std::wstring w = UTF8ToWide( szPath );
	for ( size_t i = 0; i < w.size(); i++ )
	{
		if ( w[i] == L'/' )
			w[i] = L'\\';
	}
	if ( !pszOut || nSize <= w.size() )
		return (DWORD)w.size() + 1;
	wmemcpy( pszOut, w.c_str(), w.size() + 1 );
	return (DWORD)w.size();
}

BOOL CloseHandle( HANDLE hObject )
{
	SrcboxHandle_t *p = GetHandle( hObject, SRCBOX_HANDLE_FILE );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}
	close( p->m_fd );
	p->m_nMagic = SRCBOX_HANDLE_DEAD;
	delete p;
	return TRUE;
}

BOOL SetEvent( HANDLE )
{
	return TRUE;	// nothing here waits on events: every read completes right away
}

//-----------------------------------------------------------------------------
// Attributes
//-----------------------------------------------------------------------------
static BOOL FillAttributeData( const std::string &path, WIN32_FILE_ATTRIBUTE_DATA *pData )
{
	struct stat st;
	if ( stat( path.c_str(), &st ) != 0 )
	{
		SetErrorFromErrno();
		return FALSE;
	}
	memset( pData, 0, sizeof( *pData ) );
	pData->dwFileAttributes = StatToAttributes( st, NULL );
	UnixTimeToFileTime( st.st_ctim, &pData->ftCreationTime );
	UnixTimeToFileTime( st.st_atim, &pData->ftLastAccessTime );
	UnixTimeToFileTime( st.st_mtim, &pData->ftLastWriteTime );
	if ( !S_ISDIR( st.st_mode ) )
	{
		pData->nFileSizeHigh = (DWORD)( (uint64_t)st.st_size >> 32 );
		pData->nFileSizeLow = (DWORD)( st.st_size & 0xFFFFFFFF );
	}
	SetLastError( NO_ERROR );
	return TRUE;
}

BOOL GetFileAttributesExW( LPCWSTR pszPath, GET_FILEEX_INFO_LEVELS nLevel, LPVOID pInfo )
{
	if ( !pszPath || nLevel != GetFileExInfoStandard || !pInfo )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	return FillAttributeData( Resolve( pszPath ), (WIN32_FILE_ATTRIBUTE_DATA *)pInfo );
}

BOOL GetFileAttributesExA( LPCSTR pszPath, GET_FILEEX_INFO_LEVELS nLevel, LPVOID pInfo )
{
	if ( !pszPath )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	return GetFileAttributesExW( UTF8ToWide( pszPath ).c_str(), nLevel, pInfo );
}

DWORD GetFileAttributesW( LPCWSTR pszPath )
{
	WIN32_FILE_ATTRIBUTE_DATA data;
	if ( !GetFileAttributesExW( pszPath, GetFileExInfoStandard, &data ) )
		return INVALID_FILE_ATTRIBUTES;
	return data.dwFileAttributes;
}

DWORD GetFileAttributesA( LPCSTR pszPath )
{
	if ( !pszPath )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_FILE_ATTRIBUTES;
	}
	return GetFileAttributesW( UTF8ToWide( pszPath ).c_str() );
}

//-----------------------------------------------------------------------------
// Folder listings
//-----------------------------------------------------------------------------

// Windows wildcard match, case-insensitive: '*' any run, '?' one character;
// "*.*" matches everything
static bool WildMatch( const wchar_t *pszSpec, const wchar_t *pszName )
{
	if ( !wcscmp( pszSpec, L"*.*" ) || !wcscmp( pszSpec, L"*" ) )
		return true;
	const wchar_t *pStar = NULL, *pStarName = NULL;
	while ( *pszName )
	{
		if ( *pszSpec == L'*' )
		{
			pStar = pszSpec++;
			pStarName = pszName;
		}
		else if ( *pszSpec == L'?' || towlower( *pszSpec ) == towlower( *pszName ) )
		{
			pszSpec++;
			pszName++;
		}
		else if ( pStar )
		{
			pszSpec = pStar + 1;
			pszName = ++pStarName;
		}
		else
		{
			return false;
		}
	}
	while ( *pszSpec == L'*' )
		pszSpec++;
	// "name.*" matches "name" too
	if ( pszSpec[0] == L'.' && pszSpec[1] == L'*' && !pszSpec[2] )
		return true;
	return !*pszSpec;
}

HANDLE FindFirstFileExW( LPCWSTR pszPattern, FINDEX_INFO_LEVELS, LPVOID pData, FINDEX_SEARCH_OPS nSearchOp, LPVOID, DWORD )
{
	if ( !pszPattern || !pData )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}

	std::wstring pattern( pszPattern );
	for ( size_t i = 0; i < pattern.size(); i++ )
	{
		if ( pattern[i] == L'/' )
			pattern[i] = L'\\';
	}
	size_t nSep = pattern.rfind( L'\\' );
	std::wstring dir = ( nSep == std::wstring::npos ) ? L"." : ( nSep == 0 ? L"\\" : pattern.substr( 0, nSep ) );
	std::wstring spec = ( nSep == std::wstring::npos ) ? pattern : pattern.substr( nSep + 1 );
	if ( spec.empty() )
		spec = L"*";

	std::string nativeDir;
	if ( !ResolveNative( WideToUTF8( dir.c_str() ).c_str(), nativeDir ) )
	{
		SetLastError( ERROR_PATH_NOT_FOUND );
		return INVALID_HANDLE_VALUE;
	}
	DIR *pDir = opendir( nativeDir.c_str() );
	if ( !pDir )
	{
		SetLastError( errno == ENOTDIR || errno == ENOENT ? ERROR_PATH_NOT_FOUND : Srcbox_ErrnoToWin32( errno ) );
		return INVALID_HANDLE_VALUE;
	}

	SrcboxHandle_t *p = new SrcboxHandle_t;
	p->m_nMagic = SRCBOX_HANDLE_FIND;
	p->m_fd = -1;
	p->m_nNextFind = 0;
	while ( struct dirent *pEnt = readdir( pDir ) )
	{
		std::wstring name = UTF8ToWide( pEnt->d_name );
		if ( name.empty() || name.size() >= MAX_PATH || !WildMatch( spec.c_str(), name.c_str() ) )
			continue;

		struct stat st;
		const std::string full = nativeDir + "/" + pEnt->d_name;
		if ( stat( full.c_str(), &st ) != 0 )
			continue;	// a dangling link
		if ( nSearchOp == FindExSearchLimitToDirectories && !S_ISDIR( st.st_mode ) )
			continue;

		WIN32_FIND_DATAW fd;
		memset( &fd, 0, sizeof( fd ) );
		fd.dwFileAttributes = StatToAttributes( st, pEnt->d_name );
		UnixTimeToFileTime( st.st_ctim, &fd.ftCreationTime );
		UnixTimeToFileTime( st.st_atim, &fd.ftLastAccessTime );
		UnixTimeToFileTime( st.st_mtim, &fd.ftLastWriteTime );
		if ( !S_ISDIR( st.st_mode ) )
		{
			fd.nFileSizeHigh = (DWORD)( (uint64_t)st.st_size >> 32 );
			fd.nFileSizeLow = (DWORD)( st.st_size & 0xFFFFFFFF );
		}
		wmemcpy( fd.cFileName, name.c_str(), name.size() + 1 );
		p->m_Finds.push_back( fd );
	}
	closedir( pDir );

	if ( p->m_Finds.empty() )
	{
		delete p;
		SetLastError( ERROR_FILE_NOT_FOUND );
		return INVALID_HANDLE_VALUE;
	}
	*(WIN32_FIND_DATAW *)pData = p->m_Finds[0];
	p->m_nNextFind = 1;
	SetLastError( NO_ERROR );
	return (HANDLE)p;
}

HANDLE FindFirstFileW( LPCWSTR pszPattern, LPWIN32_FIND_DATAW pData )
{
	return FindFirstFileExW( pszPattern, FindExInfoStandard, pData, FindExSearchNameMatch, NULL, 0 );
}

static void FindDataWToA( const WIN32_FIND_DATAW &w, WIN32_FIND_DATAA *pA )
{
	memset( pA, 0, sizeof( *pA ) );
	pA->dwFileAttributes = w.dwFileAttributes;
	pA->ftCreationTime = w.ftCreationTime;
	pA->ftLastAccessTime = w.ftLastAccessTime;
	pA->ftLastWriteTime = w.ftLastWriteTime;
	pA->nFileSizeHigh = w.nFileSizeHigh;
	pA->nFileSizeLow = w.nFileSizeLow;
	WideCharToMultiByte( CP_UTF8, 0, w.cFileName, -1, pA->cFileName, sizeof( pA->cFileName ), NULL, NULL );
	pA->cFileName[sizeof( pA->cFileName ) - 1] = 0;
}

HANDLE FindFirstFileA( LPCSTR pszPattern, LPWIN32_FIND_DATAA pData )
{
	if ( !pszPattern || !pData )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return INVALID_HANDLE_VALUE;
	}
	WIN32_FIND_DATAW w;
	HANDLE h = FindFirstFileW( UTF8ToWide( pszPattern ).c_str(), &w );
	if ( h != INVALID_HANDLE_VALUE )
		FindDataWToA( w, pData );
	return h;
}

BOOL FindNextFileW( HANDLE hFind, LPWIN32_FIND_DATAW pData )
{
	SrcboxHandle_t *p = GetHandle( hFind, SRCBOX_HANDLE_FIND );
	if ( !p || !pData )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}
	if ( p->m_nNextFind >= p->m_Finds.size() )
	{
		SetLastError( ERROR_NO_MORE_FILES );
		return FALSE;
	}
	*pData = p->m_Finds[p->m_nNextFind++];
	return TRUE;
}

BOOL FindNextFileA( HANDLE hFind, LPWIN32_FIND_DATAA pData )
{
	WIN32_FIND_DATAW w;
	if ( !pData || !FindNextFileW( hFind, &w ) )
		return FALSE;
	FindDataWToA( w, pData );
	return TRUE;
}

BOOL FindClose( HANDLE hFind )
{
	SrcboxHandle_t *p = GetHandle( hFind, SRCBOX_HANDLE_FIND );
	if ( !p )
	{
		SetLastError( ERROR_INVALID_HANDLE );
		return FALSE;
	}
	p->m_nMagic = SRCBOX_HANDLE_DEAD;
	delete p;
	return TRUE;
}

//-----------------------------------------------------------------------------
// Folders and files
//-----------------------------------------------------------------------------
BOOL CreateDirectoryW( LPCWSTR pszPath, LPSECURITY_ATTRIBUTES )
{
	if ( !pszPath )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	const std::string path = Resolve( pszPath );
	if ( mkdir( path.c_str(), 0755 ) != 0 )
	{
		SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

BOOL DeleteFileW( LPCWSTR pszPath )
{
	if ( !pszPath )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	std::string path;
	if ( !ResolveNative( WideToUTF8( pszPath ).c_str(), path ) )
	{
		SetLastError( ERROR_FILE_NOT_FOUND );
		return FALSE;
	}
	if ( unlink( path.c_str() ) != 0 )
	{
		SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

BOOL MoveFileExW( LPCWSTR pszFrom, LPCWSTR pszTo, DWORD nFlags )
{
	if ( !pszFrom || !pszTo )
	{
		SetLastError( ERROR_INVALID_PARAMETER );
		return FALSE;
	}
	std::string from, to;
	if ( !ResolveNative( WideToUTF8( pszFrom ).c_str(), from ) )
	{
		SetLastError( ERROR_FILE_NOT_FOUND );
		return FALSE;
	}
	const bool bToExists = ResolveNative( WideToUTF8( pszTo ).c_str(), to );
	if ( bToExists && !( nFlags & MOVEFILE_REPLACE_EXISTING ) )
	{
		SetLastError( ERROR_ALREADY_EXISTS );
		return FALSE;
	}
	if ( rename( from.c_str(), to.c_str() ) != 0 )
	{
		SetErrorFromErrno();
		return FALSE;
	}
	return TRUE;
}

LONG CompareFileTime( const FILETIME *pA, const FILETIME *pB )
{
	const unsigned long long a = ( (unsigned long long)pA->dwHighDateTime << 32 ) | pA->dwLowDateTime;
	const unsigned long long b = ( (unsigned long long)pB->dwHighDateTime << 32 ) | pB->dwLowDateTime;
	return a < b ? -1 : ( a > b ? 1 : 0 );
}

int MH_PosixQueryProtection( const void *pAddress );	// thirdparty/minhook/posix/buffer_posix.cpp

//-----------------------------------------------------------------------------
// GOT patching: points a module's imports of a libc function at a replacement.
// Calls from that module go to the replacement; everything else, including the
// replacement's own calls, still reaches libc.
//-----------------------------------------------------------------------------
namespace
{
	struct GOTPatch_t
	{
		const char	*m_pszModule;
		const char	*m_pszSymbol;
		void		*m_pReplacement;
		void		*m_pExpected;		// only replace slots holding this ( NULL: any )
		void		*m_pOriginal;		// what the first slot held
		int			m_nPatched;
	};

	uintptr_t DynPtr( uintptr_t nBase, uintptr_t nValue )
	{
		// ld.so relocates these in place; a value below the load address is still relative
		return ( nValue < nBase ) ? nBase + nValue : nValue;
	}

	bool WriteSlot( void **pSlot, void *pValue )
	{
		const uintptr_t nPage = (uintptr_t)sysconf( _SC_PAGESIZE );
		const uintptr_t nStart = (uintptr_t)pSlot & ~( nPage - 1 );
		int nOldProt = MH_PosixQueryProtection( (void *)nStart );
		if ( nOldProt < 0 )
			nOldProt = PROT_READ;
		if ( !( nOldProt & PROT_WRITE ) && mprotect( (void *)nStart, nPage, nOldProt | PROT_WRITE ) != 0 )
			return false;
		__atomic_store_n( pSlot, pValue, __ATOMIC_SEQ_CST );
		if ( !( nOldProt & PROT_WRITE ) )
			mprotect( (void *)nStart, nPage, nOldProt );
		return true;
	}

	int PatchCallback( struct dl_phdr_info *pInfo, size_t, void *pData )
	{
		GOTPatch_t *pPatch = (GOTPatch_t *)pData;
		if ( !pInfo->dlpi_name || !pInfo->dlpi_name[0] )
			return 0;
		const char *pszBase = strrchr( pInfo->dlpi_name, '/' );
		pszBase = pszBase ? pszBase + 1 : pInfo->dlpi_name;
		if ( strcmp( pszBase, pPatch->m_pszModule ) != 0 )
			return 0;

		const uintptr_t nBase = (uintptr_t)pInfo->dlpi_addr;
		const ElfW( Dyn ) *pDyn = NULL;
		for ( int i = 0; i < pInfo->dlpi_phnum; i++ )
		{
			if ( pInfo->dlpi_phdr[i].p_type == PT_DYNAMIC )
				pDyn = (const ElfW( Dyn ) *)( nBase + pInfo->dlpi_phdr[i].p_vaddr );
		}
		if ( !pDyn )
			return 1;

		uintptr_t nSymTab = 0, nStrTab = 0, nJmpRel = 0, nRela = 0;
		size_t nJmpRelSize = 0, nRelaSize = 0;
		for ( const ElfW( Dyn ) *d = pDyn; d->d_tag != DT_NULL; d++ )
		{
			switch ( d->d_tag )
			{
			case DT_SYMTAB:		nSymTab = DynPtr( nBase, d->d_un.d_ptr ); break;
			case DT_STRTAB:		nStrTab = DynPtr( nBase, d->d_un.d_ptr ); break;
			case DT_JMPREL:		nJmpRel = DynPtr( nBase, d->d_un.d_ptr ); break;
			case DT_PLTRELSZ:	nJmpRelSize = d->d_un.d_val; break;
			case DT_RELA:		nRela = DynPtr( nBase, d->d_un.d_ptr ); break;
			case DT_RELASZ:		nRelaSize = d->d_un.d_val; break;
			}
		}
		if ( !nSymTab || !nStrTab )
			return 1;

		const ElfW( Sym ) *pSyms = (const ElfW( Sym ) *)nSymTab;
		const char *pStrs = (const char *)nStrTab;
		const struct { uintptr_t m_nTable; size_t m_nSize; } tables[2] = { { nJmpRel, nJmpRelSize }, { nRela, nRelaSize } };
		for ( int t = 0; t < 2; t++ )
		{
			if ( !tables[t].m_nTable )
				continue;
			const ElfW( Rela ) *pRel = (const ElfW( Rela ) *)tables[t].m_nTable;
			const size_t nCount = tables[t].m_nSize / sizeof( ElfW( Rela ) );
			for ( size_t i = 0; i < nCount; i++ )
			{
				const unsigned int nType = ELF64_R_TYPE( pRel[i].r_info );
				if ( nType != R_X86_64_JUMP_SLOT && nType != R_X86_64_GLOB_DAT )
					continue;
				const unsigned int nSym = ELF64_R_SYM( pRel[i].r_info );
				if ( !nSym || strcmp( pStrs + pSyms[nSym].st_name, pPatch->m_pszSymbol ) != 0 )
					continue;
				void **pSlot = (void **)( nBase + pRel[i].r_offset );
				if ( pPatch->m_pExpected && *pSlot != pPatch->m_pExpected )
					continue;
				void *pOld = *pSlot;
				if ( WriteSlot( pSlot, pPatch->m_pReplacement ) )
				{
					if ( !pPatch->m_nPatched )
						pPatch->m_pOriginal = pOld;
					pPatch->m_nPatched++;
				}
			}
		}
		return 1;
	}
}

int Srcbox_PatchImport( const char *pszModule, const char *pszSymbol, void *pReplacement, void **ppOriginal, void *pExpected )
{
	GOTPatch_t patch = { pszModule, pszSymbol, pReplacement, pExpected, NULL, 0 };
	dl_iterate_phdr( PatchCallback, &patch );
	if ( ppOriginal )
		*ppOriginal = patch.m_pOriginal;
	return patch.m_nPatched;
}

#endif // !_WIN32
