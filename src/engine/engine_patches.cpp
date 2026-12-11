#include "engine_patches.h"
#include <strtools.h>
#include "tier0/dbg.h"
#ifdef CLIENT_DLL
#include "tier1/convar.h"
#endif

// Experiment;
// These detours are experimental and give us access to engine features we
// wouldn't have access to otherwise. It's a shame that we have to be this
// hacky, but it's the only way to get access to things like CheckPassword and
// ClientConnect.

DWORD_PTR GetModuleBaseAddress( HMODULE module )
{
    return reinterpret_cast< DWORD_PTR >( module );
}

DWORD_PTR FindPattern( HMODULE module, const char *pattern, const char *mask )
{
    if ( !module || !pattern || !mask )
        return 0;

#ifndef _WIN32
    // Linux: scan the module's executable segments
    SrcboxCodeRange_t ranges[ 8 ];
    int nRanges = Srcbox_GetModuleCodeRanges( module, ranges, ARRAYSIZE( ranges ) );
    size_t length = strlen( mask );
    for ( int r = 0; r < nRanges; r++ )
    {
        BYTE *data = ranges[ r ].m_pStart;
        for ( size_t i = 0; i + length <= ranges[ r ].m_nSize; i++ )
        {
            bool found = true;
            for ( size_t j = 0; j < length; j++ )
            {
                if ( mask[j] != '?' && pattern[j] != ( char )data[i + j] )
                {
                    found = false;
                    break;
                }
            }
            if ( found )
                return ( DWORD_PTR )&data[i];
        }
    }
    return 0;
#else
    PIMAGE_DOS_HEADER dos = ( PIMAGE_DOS_HEADER )module;
    PIMAGE_NT_HEADERS nt = ( PIMAGE_NT_HEADERS )( ( BYTE * )module + dos->e_lfanew );
    DWORD size = nt->OptionalHeader.SizeOfImage;
    BYTE *data = ( BYTE * )module;
    DWORD length = ( DWORD )strlen( mask );

    for ( DWORD i = 0; i <= size - length; i++ )
    {
        bool found = true;
        for ( DWORD j = 0; j < length; j++ )
        {
            if ( mask[j] != '?' && pattern[j] != ( char )data[i + j] )
            {
                found = false;
                break;
            }
        }
        if ( found )
            return ( DWORD_PTR )&data[i];
    }
    return 0;
#endif
}

//-----------------------------------------------------------------------------
// VTF 7.5 support (Alien Swarm / L4D2 / Portal 2 / CS:GO textures)
//
// A 7.5 file has the same header as 7.4. The only format change is that
// cubemaps no longer store the spheremap face, so they hold 6 faces instead of 7.
// The TF2 SDK's materialsystem.dll (x64 and x86) needs three changes in its vtf code:
//
//  1. CVTFTexture::ReadHeader rejects any minor version above 4
//     ("*** Encountered VTF file with an invalid minor version!").
//     -> accept 5, reading the same 80-byte header as 7.2-7.4.
//  2. CVTFTexture::LoadImageData reads only 6 cubemap faces for 7.0 files
//     (which had no spheremap either). -> do the same for 7.5.
//  3. CVTFTexture::ImageFileInfo (file offsets used for mip-skipped / partial
//     loads) has the same 7.0-only check. -> do the same for 7.5.
//
// The major version is always 7 at these points (ReadHeader rejects anything else),
// so the patched code only tests the minor version: (minor - 1) > 3 unsigned means
// 0 or 5, the two versions whose cubemaps have 6 faces.
//
// Each patch checks every original byte before writing, so a different
// materialsystem.dll build is left untouched. Each patch also stops matching
// once applied, so calling this twice is harmless.
//-----------------------------------------------------------------------------
struct VTFBytePatch_t
{
	const char *m_pszName;
	const char *m_pOriginal;	// bytes to find (must be unique in the module)
	const char *m_pReplacement;	// same length as m_pOriginal
	int m_nLength;
};

static const VTFBytePatch_t s_VTF75Patches[] =
{
#if !defined( _WIN32 )
	// Linux bin/linux64/materialsystem.so (GCC; same three checks, different code)

	// CVTFTexture::ReadHeader: branches on the minor version as 4 / 3 (64-byte header) / 2 / >1 bad
	//   cmp eax,4; je read40h; cmp eax,3; je read40h
	// ->
	//   lea edx,[rax-3]; cmp edx,2; jbe read40h; nop6        (3, 4 and 5 read the 7.3/7.4 header)
	{
		"ReadHeader minor version",
		"\x83\xF8\x04\x0F\x84\xA5\x00\x00\x00\x83\xF8\x03\x0F\x84\x9C\x00\x00\x00",
		"\x8D\x50\xFD\x83\xFA\x02\x0F\x86\xA2\x00\x00\x00\x66\x0F\x1F\x44\x00\x00",
		18
	},
	// CVTFTexture::LoadImageData: faces = ( major == 7 && minor <= 0 ) ? 6 : faces
	//   cmp dword [rax+4],7; jne skip; mov rax,[rbp-58h]; mov edi,[rax+8]; mov eax,6; test edi,edi; cmovg eax,[rbp-50h]; mov [rbp-50h],eax
	// ->
	//   mov edi,[rax+8]; lea eax,[rdi-1]; cmp eax,3; jbe skip; mov dword [rbp-50h],6; nop9
	{
		"LoadImageData cubemap face count",
		"\x83\x78\x04\x07\x75\x1F\x48\x8B\x45\xA8\x8B\x78\x08\xB8\x06\x00\x00\x00\x85\xFF\x0F\x4F\x45\xB0\x89\x45\xB0",
		"\x8B\x78\x08\x8D\x47\xFF\x83\xF8\x03\x76\x1A\xC7\x45\xB0\x06\x00\x00\x00\x66\x0F\x1F\x84\x00\x00\x00\x00\x00",
		27
	},
	// CVTFTexture::ImageFileInfo: same check for file offsets
	//   cmp dword [r14+8],7; jne skip; mov eax,[r14+0Ch]; test eax,eax; jg skip
	// ->
	//   mov eax,[r14+0Ch]; dec eax; cmp eax,3; jbe skip; nop4
	{
		"ImageFileInfo cubemap face count",
		"\x41\x83\x7E\x08\x07\x75\xB9\x41\x8B\x46\x0C\x85\xC0\x7F\xB1",
		"\x41\x8B\x46\x0C\xFF\xC8\x83\xF8\x03\x76\xB5\x0F\x1F\x40\x00",
		15
	},
#elif defined( PLATFORM_64BITS )
	// CVTFTexture::ReadHeader: header size by minor version
	//   mov eax,[rbp-19h]; cmp eax,4; jne; lea r8d,[rax+3Ch]; jmp read ... cmp eax,1; jbe v70
	// ->
	//   mov eax,[rbp-19h]; cmp eax,5; ja bad_version; cmp eax,1; jbe v70; mov r8d,40h; jmp read; int3 x20
	{
		"ReadHeader minor version",
		"\x8B\x45\xE7\x83\xF8\x04\x75\x06\x44\x8D\x40\x3C\xEB\x3A\x83\xF8\x03\x75\x06\x44\x8D\x40\x3D\xEB\x2F\x83\xF8\x02\x75\x06\x44\x8D\x40\x3E\xEB\x24\x83\xF8\x01\x76\x19",
		"\x8B\x45\xE7\x83\xF8\x05\x77\x21\x83\xF8\x01\x76\x35\x41\xB8\x40\x00\x00\x00\xEB\x33"
		"\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC",
		41
	},
	// CVTFTexture::LoadImageData: number of cubemap faces stored in the file
	//   cmp dword [rbp+4],7; jne; cmp dword [rbp+8],1; mov eax,6; cmovl r15d,eax
	// ->
	//   mov eax,[rbp+8]; dec eax; cmp eax,3; jbe skip; mov r15d,6; nop3
	{
		"LoadImageData cubemap face count",
		"\x83\x7D\x04\x07\x75\x0D\x83\x7D\x08\x01\xB8\x06\x00\x00\x00\x44\x0F\x4C\xF8",
		"\x8B\x45\x08\xFF\xC8\x83\xF8\x03\x76\x09\x41\xBF\x06\x00\x00\x00\x0F\x1F\x00",
		19
	},
	// CVTFTexture::ImageFileInfo: same check for file offsets
	//   cmp dword [rbx+8],7; jne skip; cmp dword [rbx+0Ch],1; jge skip
	// ->
	//   mov eax,[rbx+0Ch]; dec eax; cmp eax,3; jbe skip; nop2
	{
		"ImageFileInfo cubemap face count",
		"\x83\x7B\x08\x07\x75\x15\x83\x7B\x0C\x01\x7D\x0F",
		"\x8B\x43\x0C\xFF\xC8\x83\xF8\x03\x76\x11\x66\x90",
		12
	},
#else
	// x86 materialsystem.dll (bin/materialsystem.dll of the same SDK build)

	// CVTFTexture::ReadHeader: header size by minor version
	//   mov eax,[ebp-78h]; cmp eax,4; jne; mov eax,40h; jmp read; ... cmp eax,1; je v70; test eax,eax; je v70
	// ->
	//   mov eax,[ebp-78h]; cmp eax,5; ja bad_version; cmp eax,1; jbe v70; mov eax,40h; jmp read; int3 x28
	{
		"ReadHeader minor version",
		"\x8B\x45\x88\x83\xF8\x04\x75\x07\xB8\x40\x00\x00\x00\xEB\x3E\x83\xF8\x03\x75\x07\xB8\x40\x00\x00\x00\xEB\x32"
		"\x83\xF8\x02\x75\x07\xB8\x40\x00\x00\x00\xEB\x26\x83\xF8\x01\x74\x1C\x85\xC0\x74\x18",
		"\x8B\x45\x88\x83\xF8\x05\x77\x28\x83\xF8\x01\x76\x3B\xB8\x40\x00\x00\x00\xEB\x39"
		"\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC\xCC",
		48
	},
	// CVTFTexture::LoadImageData: number of cubemap faces stored in the file
	//   mov eax,[ebp+0Ch]; cmp dword [eax+4],7; jne; cmp dword [eax+8],1; mov ecx,6; cmovl ebx,ecx
	// ->
	//   mov eax,[ebp+0Ch]; mov eax,[eax+8]; dec eax; cmp eax,3; jbe skip; mov ebx,6; nop4
	{
		"LoadImageData cubemap face count",
		"\x8B\x45\x0C\x83\x78\x04\x07\x75\x0F\x83\x78\x08\x01\xB9\x06\x00\x00\x00\x0F\x4C\xD9",
		"\x8B\x45\x0C\x8B\x40\x08\x48\x83\xF8\x03\x76\x0C\xBB\x06\x00\x00\x00\x0F\x1F\x40\x00",
		21
	},
	// CVTFTexture::ImageFileInfo: same check for file offsets
	//   cmp dword [esi+4],7; jne skip; cmp dword [esi+8],1; jge skip
	// ->
	//   mov eax,[esi+8]; dec eax; cmp eax,3; jbe skip; nop3
	{
		"ImageFileInfo cubemap face count",
		"\x83\x7E\x04\x07\x75\x1A\x83\x7E\x08\x01\x7D\x14",
		"\x8B\x46\x08\x48\x83\xF8\x03\x76\x17\x0F\x1F\x00",
		12
	},
#endif
};

static BYTE *FindUniqueBytes( HMODULE module, const char *pBytes, int nLength )
{
#ifndef _WIN32
	// Linux: the module's executable segments
	SrcboxCodeRange_t ranges[ 8 ];
	int nRanges = Srcbox_GetModuleCodeRanges( module, ranges, ARRAYSIZE( ranges ) );
	BYTE *pFound = NULL;
	for ( int r = 0; r < nRanges; r++ )
	{
		BYTE *pStart = ranges[ r ].m_pStart;
		for ( size_t j = 0; j + nLength <= ranges[ r ].m_nSize; j++ )
		{
			if ( memcmp( pStart + j, pBytes, nLength ) != 0 )
				continue;
			if ( pFound )
				return NULL;	// not unique, don't touch anything
			pFound = pStart + j;
		}
	}
	return pFound;
#else
	PIMAGE_DOS_HEADER dos = ( PIMAGE_DOS_HEADER )module;
	PIMAGE_NT_HEADERS nt = ( PIMAGE_NT_HEADERS )( ( BYTE * )module + dos->e_lfanew );
	PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION( nt );

	BYTE *pFound = NULL;
	for ( int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++ )
	{
		if ( !( sec->Characteristics & IMAGE_SCN_MEM_EXECUTE ) )
			continue;

		BYTE *pStart = ( BYTE * )module + sec->VirtualAddress;
		DWORD nSize = sec->Misc.VirtualSize;
		for ( DWORD j = 0; j + nLength <= nSize; j++ )
		{
			if ( memcmp( pStart + j, pBytes, nLength ) != 0 )
				continue;
			if ( pFound )
				return NULL;	// not unique, don't touch anything
			pFound = pStart + j;
		}
	}
	return pFound;
#endif
}

void ApplyVTFPatch()
{
	static bool s_bApplied = false;
	if ( s_bApplied )
		return;

	HMODULE hMaterialSys = GetModuleHandleA( "materialsystem.dll" );
	if ( !hMaterialSys )
		return;
	s_bApplied = true;

	// Find every site first so the patch is all-or-nothing.
	BYTE *pSites[ ARRAYSIZE( s_VTF75Patches ) ];
	for ( int i = 0; i < ARRAYSIZE( s_VTF75Patches ); i++ )
	{
		pSites[i] = FindUniqueBytes( hMaterialSys, s_VTF75Patches[i].m_pOriginal, s_VTF75Patches[i].m_nLength );
		if ( !pSites[i] )
		{
			// Already patched, or a different materialsystem.dll build
			Warning( "VTF 7.5 patch: \"%s\" not found in materialsystem.dll, VTF 7.5 support not enabled\n", s_VTF75Patches[i].m_pszName );
			return;
		}
	}

	for ( int i = 0; i < ARRAYSIZE( s_VTF75Patches ); i++ )
	{
		const VTFBytePatch_t &patch = s_VTF75Patches[i];
		DWORD oldProtect;
		if ( !VirtualProtect( pSites[i], patch.m_nLength, PAGE_EXECUTE_READWRITE, &oldProtect ) )
			continue;
		memcpy( pSites[i], patch.m_pReplacement, patch.m_nLength );
		VirtualProtect( pSites[i], patch.m_nLength, oldProtect, &oldProtect );
		FlushInstructionCache( GetCurrentProcess(), pSites[i], patch.m_nLength );
	}
}

//-----------------------------------------------------------------------------
// Raised map (BSP) limits, like live TF2's 2025 update, as far as this engine.dll
// allows without rewriting its loaders. Only load-time count checks whose arrays
// are allocated from the map's own lump sizes are raised:
//
//  - brushes  8192 -> 32768 (CollisionBSPData_LoadBrushes, "Map has too many brushes").
//    cbrush_t is allocated per map; leaf brush lists hold 16-bit indices, so 32768 fits.
//  - texinfo 12288 -> 32768 (CollisionBSPData_LoadTexinfo, "Map has too many surfaces").
//    Allocated per map; faces/brush sides store texinfo as a 16-bit signed index.
//
// Not raised, because this build stores them in fixed or 16-bit storage:
//  - brush sides (65536): cbrush_t keeps firstbrushside/numsides as 16-bit values.
//  - displacements (2048): DispInfo_LoadDisplacements reads them into a fixed
//    2048-entry array on its stack.
// Overlays, internal entities/static props and t-junctions have no engine check
// here; those limits live in vbsp.
//
// Each patch checks the original bytes (unique in the module) before writing, so a
// different engine.dll build is left alone, and applying twice is harmless.
//-----------------------------------------------------------------------------
static const VTFBytePatch_t s_BSPLimitPatches[] =
{
#if !defined( _WIN32 )
	// Linux bin/linux64/engine.so
	// shr rdx,3; cmp edx,2000h; mov [rbp-168h],rdx; jle  ->  cmp edx,8000h
	{
		"brushes 8192 -> 32768",
		"\x48\xC1\xEA\x03\x81\xFA\x00\x20\x00\x00\x48\x89\x95\x98\xFE\xFF\xFF\x7E",
		"\x48\xC1\xEA\x03\x81\xFA\x00\x80\x00\x00\x48\x89\x95\x98\xFE\xFF\xFF\x7E",
		18
	},
	// cmp ebx,3000h; jle; lea rdi,"Map has too many surfaces"  ->  cmp ebx,8000h
	{
		"texinfo 12288 -> 32768",
		"\x81\xFB\x00\x30\x00\x00\x7E\x0E\x48\x8D\x3D",
		"\x81\xFB\x00\x80\x00\x00\x7E\x0E\x48\x8D\x3D",
		11
	},
#elif defined( PLATFORM_64BITS )
	// shr rbx,3; cmp ebx,2000h; jle  ->  cmp ebx,8000h
	{
		"brushes 8192 -> 32768",
		"\x48\xC1\xEB\x03\x81\xFB\x00\x20\x00\x00\x7E\x0C",
		"\x48\xC1\xEB\x03\x81\xFB\x00\x80\x00\x00\x7E\x0C",
		12
	},
	// jmp; cmp ebp,3000h; jle  ->  cmp ebp,8000h
	{
		"texinfo 12288 -> 32768",
		"\xEB\x0F\x81\xFD\x00\x30\x00\x00\x7E\x0C",
		"\xEB\x0F\x81\xFD\x00\x80\x00\x00\x7E\x0C",
		10
	},
#else
	// x86 engine.dll: shr ebx,3; cmp ebx,2000h; jle  ->  cmp ebx,8000h
	{
		"brushes 8192 -> 32768",
		"\xC1\xEB\x03\x81\xFB\x00\x20\x00\x00\x7E\x0D",
		"\xC1\xEB\x03\x81\xFB\x00\x80\x00\x00\x7E\x0D",
		11
	},
	// jmp; cmp ebx,3000h; jle  ->  cmp ebx,8000h
	{
		"texinfo 12288 -> 32768",
		"\xEB\x0D\x81\xFB\x00\x30\x00\x00\x7E\x0D",
		"\xEB\x0D\x81\xFB\x00\x80\x00\x00\x7E\x0D",
		10
	},
#endif
};

void ApplyBSPLimitsPatch()
{
	static bool s_bApplied = false;
	if ( s_bApplied )
		return;

	HMODULE hEngine = GetModuleHandleA( "engine.dll" );
	if ( !hEngine )
		return;
	s_bApplied = true;

	// Each limit is independent; apply whichever ones match this build
	for ( int i = 0; i < ARRAYSIZE( s_BSPLimitPatches ); i++ )
	{
		const VTFBytePatch_t &patch = s_BSPLimitPatches[i];
		BYTE *pSite = FindUniqueBytes( hEngine, patch.m_pOriginal, patch.m_nLength );
		if ( !pSite )
		{
			// Already patched (client and server both apply it), or a different engine.dll build
			if ( !FindUniqueBytes( hEngine, patch.m_pReplacement, patch.m_nLength ) )
				DevWarning( "BSP limits patch: \"%s\" not found in engine.dll, left unchanged\n", patch.m_pszName );
			continue;
		}

		DWORD oldProtect;
		if ( !VirtualProtect( pSite, patch.m_nLength, PAGE_EXECUTE_READWRITE, &oldProtect ) )
			continue;
		memcpy( pSite, patch.m_pReplacement, patch.m_nLength );
		VirtualProtect( pSite, patch.m_nLength, oldProtect, &oldProtect );
		FlushInstructionCache( GetCurrentProcess(), pSite, patch.m_nLength );
		DevMsg( "BSP limits patch: %s\n", patch.m_pszName );
	}
}

//-----------------------------------------------------------------------------
// Level loads: hold the last frame on screen with LOADING over it (like
// singleplayer HL2) instead of black UI-only frames.
//
// 1) SCR_UpdateScreen does, while a level is loading:
//        if ( scr_disabled_for_loading ) {
//            if ( !Host_IsSinglePlayerGame() )   // maxplayers 1 only
//                V_RenderVGuiOnly();             // clear to black, paint UI panels, Present
//            return;
//        }
//    The V_RenderVGuiOnly call is removed, so nothing is presented while loading.
//
//    x64 engine.dll, SCR_UpdateScreen (engine.dll+0xE8B78 in this build):
//      44 38 25 ? ? ? ?   cmp  [scr_disabled_for_loading], r12b
//      74 17              je   (not loading)
//      E8 ? ? ? ?         call Host_IsSinglePlayerGame
//      84 C0              test al, al
//      0F 85 ? ? ? ?      jnz  (return)
//      E8 ? ? ? ?         call V_RenderVGuiOnly          <- 5-byte NOP
//      E9                 jmp  (return)
//    scr_drawloading is the byte right after scr_disabled_for_loading.
//
// 2) Between the client leaving the old map and being fully in the new one,
//    V_RenderView can't draw the world ( bCanRenderWorld = host_state.worldmodel
//    && cl.m_nSignonState == SIGNONSTATE_FULL ), so it falls back to
//    V_RenderVGuiOnly_NoSwap, which clears to black first. That covers the frames
//    before SCR_BeginLoadingPlaque, its two forced frames, and the ones after it.
//    The clear's color flag becomes
//        !( scr_drawloading || host_state.worldmodel )
//    so while a map is loaded (or loading) the UI panels and LOADING are drawn
//    over the last game frame still in the backbuffer. With no map (main menu)
//    it still clears. The check doesn't fit in place, so the site jumps to a
//    small stub written into the unused tail of engine.dll's .text section.
//
//    x64 engine.dll, V_RenderVGuiOnly_NoSwap (engine.dll+0x12EE71 in this build):
//      48 8B 03           mov  rax, [rbx]
//      41 B0 01           mov  r8b, 1                    \
//      45 33 C9           xor  r9d, r9d                   |  replaced (13 bytes) with
//      41 0F B6 D0        movzx edx, r8b                  |    jmp stub ; 8-byte NOP
//      48 8B CB           mov  rcx, rbx                  /
//      FF 50 60           call [rax+60h]                 pRenderContext->ClearBuffers( color, depth, stencil )
//      E8 ? ? ? ?         call EngineVGui
//      BA 05 00 00 00     mov  edx, 5                    Paint( PAINT_UIPANELS | PAINT_CURSOR )
//    host_state.worldmodel comes from V_RenderView (engine.dll+0x12EEEA):
//      48 83 3D ? ? ? ? 00   cmp  host_state.worldmodel, 0
//      74 ?                  je
//      83 3D ? ? ? ? 06      cmp  cl.m_nSignonState, SIGNONSTATE_FULL
//      75 ?                  jne
//      B3 01                 mov  bl, 1
//
// srcbox_loading_holdframe 0 puts the original code back.
//-----------------------------------------------------------------------------
static void DisableWindowGhosting()
{
#if defined( CLIENT_DLL ) && defined( _WIN32 )
	// A level load blocks the main thread (and its message pump) for several
	// seconds. After ~5 s without messages Windows decides the game window is
	// hung and covers it with a DWM "ghost" window, which shows up black over the
	// held frame. Keep Windows from doing that; the window just keeps showing the
	// last presented frame (LOADING) until the load finishes.
	DisableProcessWindowsGhosting();
#endif
}

#if defined( CLIENT_DLL ) && defined( _WIN32 ) && defined( PLATFORM_64BITS )
struct LoadingFrameSite_t
{
	BYTE* m_pSite;
	int m_nLength;
	BYTE m_Original[16];
	BYTE m_Patched[16];
};
static LoadingFrameSite_t s_LoadingFrameSites[2];
static int s_nLoadingFrameSites = 0;

static void SetLoadingFramePatch(bool bHoldFrame)
{
	for (int i = 0; i < s_nLoadingFrameSites; i++)
	{
		LoadingFrameSite_t& site = s_LoadingFrameSites[i];
		const BYTE* pBytes = bHoldFrame ? site.m_Patched : site.m_Original;
		if (memcmp(site.m_pSite, pBytes, site.m_nLength) == 0)
			continue;

		DWORD oldProtect;
		if (!VirtualProtect(site.m_pSite, site.m_nLength, PAGE_EXECUTE_READWRITE, &oldProtect))
			continue;
		memcpy(site.m_pSite, pBytes, site.m_nLength);
		VirtualProtect(site.m_pSite, site.m_nLength, oldProtect, &oldProtect);
		FlushInstructionCache(GetCurrentProcess(), site.m_pSite, site.m_nLength);
	}
}

static void LoadingHoldFrameChanged(IConVar* pConVar, const char* pOldValue, float flOldValue)
{
	ConVarRef var(pConVar);
	SetLoadingFramePatch(var.GetBool());
}

static ConVar srcbox_loading_holdframe("srcbox_loading_holdframe", "1", FCVAR_ARCHIVE,
	"Keep the last frame on screen with LOADING over it while a level loads (singleplayer HL2 behaviour), instead of black UI-only frames.",
	LoadingHoldFrameChanged);

void ApplyLoadingFramePatch()
{
	DisableWindowGhosting();

	static bool s_bApplied = false;
	if (s_bApplied)
		return;

	HMODULE hEngine = GetModuleHandleA("engine.dll");
	if (!hEngine)
		return;
	s_bApplied = true;

	BYTE* pUpdateScreen = (BYTE*)FindPattern(hEngine,
		"\x44\x38\x25\x00\x00\x00\x00\x74\x17\xE8\x00\x00\x00\x00\x84\xC0\x0F\x85\x00\x00\x00\x00\xE8\x00\x00\x00\x00\xE9",
		"xxx????xxx????xxxx????x????x");
	BYTE* pNoSwap = (BYTE*)FindPattern(hEngine,
		"\x48\x8B\x03\x41\xB0\x01\x45\x33\xC9\x41\x0F\xB6\xD0\x48\x8B\xCB\xFF\x50\x60\xE8\x00\x00\x00\x00\xBA\x05\x00\x00\x00",
		"xxxxxxxxxxxxxxxxxxxx????xxxxx");
	BYTE* pRenderView = (BYTE*)FindPattern(hEngine,
		"\x48\x83\x3D\x00\x00\x00\x00\x00\x74\x00\x83\x3D\x00\x00\x00\x00\x06\x75\x00\xB3\x01",
		"xxx????xx?xx????xx?xx");
	if (!pUpdateScreen || !pNoSwap || !pRenderView)
	{
		DevWarning("Loading frame patch: %s not found in engine.dll, left unchanged\n",
			!pUpdateScreen ? "SCR_UpdateScreen" : !pNoSwap ? "V_RenderVGuiOnly_NoSwap" : "V_RenderView");
		return;
	}

	// host_state.worldmodel, from V_RenderView's cmp qword ptr [rip+rel32], 0
	BYTE* pWorldModel = pRenderView + 8 + *(int*)(pRenderView + 3);

	// The stub goes in the zero-filled tail of .text (between the end of the code
	// and the end of its last page), which is mapped executable but never used
	static const int STUB_SIZE = 37;
	BYTE* pStub = NULL;
	{
		PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)hEngine;
		PIMAGE_NT_HEADERS nt = (PIMAGE_NT_HEADERS)((BYTE*)hEngine + dos->e_lfanew);
		PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
		for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
		{
			if (memcmp(sec->Name, ".text", 6) != 0)
				continue;
			DWORD nEnd = sec->VirtualAddress + sec->Misc.VirtualSize;
			DWORD nStart = (nEnd + 15) & ~15u;
			DWORD nPageEnd = (nEnd + 0xFFF) & ~0xFFFu;
			if (nStart + STUB_SIZE <= nPageEnd)
				pStub = (BYTE*)hEngine + nStart;
			break;
		}
	}
	if (!pStub)
	{
		DevWarning("Loading frame patch: no room for the stub in engine.dll, left unchanged\n");
		return;
	}
	for (int i = 0; i < STUB_SIZE; i++)
	{
		if (pStub[i] != 0 && pStub[0] != 0x31)	// zero-filled, or our stub from an earlier load
		{
			DevWarning("Loading frame patch: .text tail of engine.dll isn't empty, left unchanged\n");
			return;
		}
	}

	// scr_disabled_for_loading, from the cmp's RIP-relative operand; scr_drawloading follows it
	BYTE* pDisabledForLoading = pUpdateScreen + 7 + *(int*)(pUpdateScreen + 3);
	BYTE* pDrawLoading = pDisabledForLoading + 1;

	// 1) SCR_UpdateScreen: NOP the call V_RenderVGuiOnly
	{
		LoadingFrameSite_t& site = s_LoadingFrameSites[0];
		site.m_pSite = pUpdateScreen + 22;
		site.m_nLength = 5;
		memcpy(site.m_Original, site.m_pSite, 5);
		static const BYTE s_Nop5[5] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };
		memcpy(site.m_Patched, s_Nop5, 5);
	}

	// 2) V_RenderVGuiOnly_NoSwap: ClearBuffers( !( scr_drawloading || host_state.worldmodel ), true, false )
	{
		LoadingFrameSite_t& site = s_LoadingFrameSites[1];
		site.m_pSite = pNoSwap + 3;
		site.m_nLength = 13;
		memcpy(site.m_Original, site.m_pSite, 13);
		BYTE* pReturn = site.m_pSite + 13;	// call [rax+60h]

		BYTE stub[STUB_SIZE];
		BYTE* p = stub;
		int nRel;
		*p++ = 0x31; *p++ = 0xD2;							// xor  edx, edx
		*p++ = 0x80; *p++ = 0x3D;							// cmp  byte ptr [scr_drawloading], 0
		nRel = (int)(pDrawLoading - (pStub + (p - stub) + 5));
		memcpy(p, &nRel, 4); p += 4; *p++ = 0x00;
		*p++ = 0x75; *p++ = 0x0C;							// jne  done
		*p++ = 0x48; *p++ = 0x83; *p++ = 0x3D;				// cmp  qword ptr [host_state.worldmodel], 0
		nRel = (int)(pWorldModel - (pStub + (p - stub) + 5));
		memcpy(p, &nRel, 4); p += 4; *p++ = 0x00;
		*p++ = 0x75; *p++ = 0x02;							// jne  done
		*p++ = 0xB2; *p++ = 0x01;							// mov  dl, 1
		// done:
		*p++ = 0x41; *p++ = 0xB0; *p++ = 0x01;				// mov  r8b, 1      (clear depth)
		*p++ = 0x45; *p++ = 0x33; *p++ = 0xC9;				// xor  r9d, r9d    (no stencil)
		*p++ = 0x48; *p++ = 0x8B; *p++ = 0xCB;				// mov  rcx, rbx
		*p++ = 0xE9;										// jmp  back to the ClearBuffers call
		nRel = (int)(pReturn - (pStub + (p - stub) + 4));
		memcpy(p, &nRel, 4); p += 4;
		Assert(p - stub == STUB_SIZE);

		DWORD oldProtect;
		if (!VirtualProtect(pStub, STUB_SIZE, PAGE_EXECUTE_READWRITE, &oldProtect))
		{
			DevWarning("Loading frame patch: couldn't write the stub, left unchanged\n");
			return;
		}
		memcpy(pStub, stub, STUB_SIZE);
		VirtualProtect(pStub, STUB_SIZE, oldProtect, &oldProtect);
		FlushInstructionCache(GetCurrentProcess(), pStub, STUB_SIZE);

		p = site.m_Patched;
		*p++ = 0xE9;										// jmp  stub
		nRel = (int)(pStub - (site.m_pSite + 5));
		memcpy(p, &nRel, 4); p += 4;
		static const BYTE s_Nop8[8] = { 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00 };
		memcpy(p, s_Nop8, 8);
	}

	s_nLoadingFrameSites = 2;
	SetLoadingFramePatch(srcbox_loading_holdframe.GetBool());
	DevMsg("Loading frame patch: applied at engine.dll+0x%X and engine.dll+0x%X\n",
		(unsigned int)(s_LoadingFrameSites[0].m_pSite - (BYTE*)hEngine),
		(unsigned int)(s_LoadingFrameSites[1].m_pSite - (BYTE*)hEngine));
}
#else
void ApplyLoadingFramePatch()
{
	DisableWindowGhosting();
}
#endif

void ApplyDetoursOnDllStartup()
{
    // Both DLLs (a dedicated server has no client.dll); a no-op the second time. Before
    // MinHook, which fails with "already initialized" in the second DLL of a listen server.
    ApplyBSPLimitsPatch();

    if ( MH_Initialize() != MH_OK )
    {
        // DevWarning( "Failed to initialize MinHook.\n" );
        return;
    }

#if defined( CLIENT_DLL )
    ApplyVTFPatch();

#elif defined( GAME_DLL )
    // HandleCheckPasswordDetour();
    ApplyClientConnectDetour();
#endif
}

void NotifyDetoursOnLevelShutdown()
{
#if defined( CLIENT_DLL )

#elif defined( GAME_DLL )
    // UpdateCheckPasswordDetourOnLevelShutdown();
#endif
}
