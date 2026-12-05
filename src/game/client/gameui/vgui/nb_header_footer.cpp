#include "cbase.h"
#include "nb_header_footer.h"
#include "vgui_controls/Label.h"
#include "vgui_controls/ImagePanel.h"
#include <vgui/ISurface.h>
#include "VGUIMatSurface/IMatSystemSurface.h"
#include "video/ivideoservices.h"
#include "strtools.h"
#include "materialsystem/imesh.h"
#include "materialsystem/imaterial.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

#define PHYSBOX_MAINMENU "media/mainmenu.bik"
#define PHYSBOX_OPTIONS "media/bg_04_fx.bik"

CBackgroundMovie *g_pBackgroundMovie = NULL;

CBackgroundMovie* BackgroundMovie()
{
	if ( !g_pBackgroundMovie )
	{
		g_pBackgroundMovie = new CBackgroundMovie();
	}
	return g_pBackgroundMovie;
}

CBackgroundMovie::CBackgroundMovie()
{
	m_pMaterial = nullptr;
	m_nTextureID = -1;
	m_szCurrentMovie[0] = 0;
	m_nLastGameState = -1;
	m_flMaxU = m_flMaxV = 1.0f;
	m_flAspectRatio = 16.0f / 9.0f;
}

CBackgroundMovie::~CBackgroundMovie()
{
	ClearCurrentMovie();
}

void CBackgroundMovie::SetCurrentMovie( const char *szFilename )
{
	float			m_flU;	// U,V ranges for video on its sheet
	float			m_flV;

	if ( Q_strcmp( m_szCurrentMovie, szFilename ) )
	{
		ClearCurrentMovie();

		char szMaterialName[MAX_PATH];
		static int g_nGlobalAVIAllocationCount = 0;
		Q_snprintf(szMaterialName, sizeof(szMaterialName), "BackgroundAVIMaterial%i", g_nGlobalAVIAllocationCount++);

		if ( !g_pVideo )
			return;

		m_pMaterial = g_pVideo->CreateVideoMaterial( szMaterialName, szFilename, "GAME", VideoPlaybackFlags::LOOP_VIDEO );

		if ( !m_pMaterial )
		{
			static int s_nWarnings = 0;
			if ( s_nWarnings++ < 3 )
				Warning( "[Menu video] couldn't open %s ( video services result %d )\n", szFilename, ( int )g_pVideo->GetLastResult() );

			Q_snprintf( m_szCurrentMovie, sizeof( m_szCurrentMovie ), "%s", szFilename );
		}

		if (m_pMaterial)
		{
			Q_snprintf(m_szCurrentMovie, sizeof(m_szCurrentMovie), "%s", szFilename);

			m_pMaterial->GetVideoTexCoordRange(&m_flMaxU, &m_flMaxV);
			int iVidW, iVidH;
			m_pMaterial->GetVideoImageSize(&iVidW, &iVidH);
			m_flAspectRatio = iVidW / (float)iVidH;
		}
	}
}

void CBackgroundMovie::ClearCurrentMovie()
{
	if (m_pMaterial != nullptr)
	{
		VideoResult_t result = g_pVideo->DestroyVideoMaterial(m_pMaterial);

		m_pMaterial = nullptr;
		m_nTextureID = -1;

		m_flMaxU = m_flMaxV = 1.0f;
		m_flAspectRatio = 16.0f / 9.0f;

		if (result != VideoResult_t::SUCCESS)
		{
			Error("[Movie UI] Failed to destroy background movie!");
		}
	}
}

int CBackgroundMovie::SetTextureMaterial()
{
	if ( m_pMaterial == nullptr )
		return -1;

	if ( m_nTextureID == -1 )
	{
		m_nTextureID = g_pMatSystemSurface->CreateNewTextureID( true );
	}

	g_pMatSystemSurface->DrawSetTextureMaterial( m_nTextureID, m_pMaterial->GetMaterial() );

	return m_nTextureID;
}

void CBackgroundMovie::Update()
{

	if (engine->IsConnected() && GameRules())
	{
		// NOT USED
#if 0
		// used for alien swarms loading, options, etc...
		// 
		// Do something based on the gamerules...
		int nGameState = 1;
		if ( nGameState != m_nLastGameState )
		{
			DevMsg( "Attempting to play widescreen video\n" );
			if ( m_pMaterial )
				m_pMaterial->SetLooping(true);

			SetCurrentMovie(PHYSBOX_OPTIONS);
			m_nLastGameState = nGameState;
		}
#endif
	}
	else
	{
		int nGameState = 0;
		if (nGameState != m_nLastGameState)
		{
			SetCurrentMovie(PHYSBOX_MAINMENU);
			m_nLastGameState = nGameState;
		}
	}

	if (m_pMaterial)
	{
		if ( m_pMaterial->IsFinishedPlaying() )
		{
			char szMovie[ MAX_PATH ];
			Q_strncpy( szMovie, m_szCurrentMovie, sizeof( szMovie ) );
			ClearCurrentMovie();
			m_szCurrentMovie[0] = 0;
			SetCurrentMovie( szMovie );
		}
		else
		{
			const float flTime = m_pMaterial->GetCurrentVideoTime();
			const float flDuration = m_pMaterial->GetVideoDuration();
			if ( flDuration > 0.0f && flTime + 0.1f >= flDuration )
				m_pMaterial->SetTime( 0 );
		}

		if ( m_pMaterial )
			m_pMaterial->Update();
	}
}

bool CBackgroundMovie::Draw( int x, int y, int w, int h, float flAlpha )
{
	if ( !m_pMaterial || !m_pMaterial->GetMaterial() )
		return false;

#ifdef PLATFORM_32BITS
	if ( SetTextureMaterial() == -1 )
		return false;

	surface()->DrawSetColor( 255, 255, 255, ( int )( flAlpha * 255.0f ) );
	surface()->DrawTexturedRect( x, y, x + ( int )( w / MaxU() ), y + ( int )( h / MaxV() ) );
	return true;
#else

	CMatRenderContextPtr pRenderContext( materials );

	pRenderContext->MatrixMode( MATERIAL_VIEW );
	pRenderContext->PushMatrix();
	pRenderContext->LoadIdentity();

	pRenderContext->MatrixMode( MATERIAL_PROJECTION );
	pRenderContext->PushMatrix();
	pRenderContext->LoadIdentity();

	pRenderContext->Bind( m_pMaterial->GetMaterial(), NULL );

	CMeshBuilder meshBuilder;
	IMesh *pMesh = pRenderContext->GetDynamicMesh( true );
	meshBuilder.Begin( pMesh, MATERIAL_QUADS, 1 );

	int vx, vy, vw, vh;
	pRenderContext->GetViewport( vx, vy, vw, vh );

	// screen pixels to -1..1
	const float flLeftX = FLerp( -1, 1, 0, vw, x );
	const float flRightX = FLerp( -1, 1, 0, vw, x + w - 1 );
	const float flTopY = FLerp( 1, -1, 0, vh, y );
	const float flBottomY = FLerp( 1, -1, 0, vh, y + h - 1 );

	// only the part of the sheet the video fills, less a pixel so the edge doesn't bleed
	const float flRightU = MaxU() - ( 1.0f / ( float )MAX( w, 1 ) );
	const float flBottomV = MaxV() - ( 1.0f / ( float )MAX( h, 1 ) );

	for ( int corner = 0; corner < 4; corner++ )
	{
		const bool bLeft = ( corner == 0 ) || ( corner == 3 );
		meshBuilder.Position3f( bLeft ? flLeftX : flRightX, ( corner & 2 ) ? flBottomY : flTopY, 0.0f );
		meshBuilder.Normal3f( 0.0f, 0.0f, 1.0f );
		meshBuilder.TexCoord2f( 0, bLeft ? 0.0f : flRightU, ( corner & 2 ) ? flBottomV : 0.0f );
		meshBuilder.TangentS3f( 0.0f, 1.0f, 0.0f );
		meshBuilder.TangentT3f( 1.0f, 0.0f, 0.0f );
		meshBuilder.Color4f( 1.0f, 1.0f, 1.0f, flAlpha );
		meshBuilder.AdvanceVertex();
	}

	meshBuilder.End();
	pMesh->Draw();

	pRenderContext->MatrixMode( MATERIAL_VIEW );
	pRenderContext->PopMatrix();

	pRenderContext->MatrixMode( MATERIAL_PROJECTION );
	pRenderContext->PopMatrix();

	return true;
#endif
}

// ======================================

CNB_Header_Footer::CNB_Header_Footer( vgui::Panel *parent, const char *name ) : BaseClass( parent, name )
{
	// == MANAGED_MEMBER_CREATION_START: Do not edit by hand ==
	m_pBackground = new vgui::Panel( this, "Background" );
	m_pBackgroundImage = new vgui::ImagePanel( this, "BackgroundImage" );	
	m_pTitle = new vgui::Label( this, "Title", "" );
	m_pBottomBar = new vgui::Panel( this, "BottomBar" );
	m_pBottomBarLine = new vgui::Panel( this, "BottomBarLine" );
	m_pTopBar = new vgui::Panel( this, "TopBar" );
	m_pTopBarLine = new vgui::Panel( this, "TopBarLine" );
	// == MANAGED_MEMBER_CREATION_END ==
	m_pGradientBar = new CNB_Gradient_Bar( this, "GradientBar" );
	m_pGradientBar->SetZPos( 2 );

	m_bHeaderEnabled = true;
	m_bFooterEnabled = true;
	m_bMovieEnabled = true;
	m_bGradientBarEnabled = 0;
	m_nTitleStyle = NB_TITLE_MEDIUM;
	m_nBackgroundStyle = NB_BACKGROUND_TRANSPARENT_BLUE;
	m_nGradientBarY = 0;
	m_nGradientBarHeight = 480;
}

CNB_Header_Footer::~CNB_Header_Footer()
{

}

ConVar asw_background_color( "asw_background_color", "16 32 46 128", FCVAR_NONE, "Color of background tinting in briefing screens" );

void CNB_Header_Footer::ApplySchemeSettings( vgui::IScheme *pScheme )
{
	BaseClass::ApplySchemeSettings( pScheme );
	
	LoadControlSettings( "resource/ui/nb_header_footer.res" );

	// TODO: Different image in widescreen to avoid stretching
	// this image is no longer used
	//m_pBackgroundImage->SetImage( "lobby/swarm_background01" );

	switch( m_nTitleStyle )
	{
		case NB_TITLE_BRIGHT: m_pTitle->SetFgColor( Color( 255, 255, 255, 255 ) ); break;
		case NB_TITLE_MEDIUM: m_pTitle->SetFgColor( Color( 47, 79, 111, 255 ) ); break;
	}

	switch( m_nBackgroundStyle )
	{
		case NB_BACKGROUND_DARK:
			{
				m_pBackground->SetVisible( true );
				m_pBackgroundImage->SetVisible( false );
				m_pBackground->SetBgColor( Color( 0, 0, 0, 230 ) );
				break;
			}
		case NB_BACKGROUND_TRANSPARENT_BLUE:
			{
				m_pBackground->SetVisible( true );
				m_pBackgroundImage->SetVisible( false );
				color32 asw_color{0,0,0,0};
				UTIL_StringToColor32(&asw_color, asw_background_color.GetString());
				m_pBackground->SetBgColor( Color(asw_color.r, asw_color.g, asw_color.b, asw_color.a) );
				break;
			}
		case NB_BACKGROUND_TRANSPARENT_RED:
			{
				m_pBackground->SetVisible( true );
				m_pBackgroundImage->SetVisible( false );
				m_pBackground->SetBgColor( Color( 128, 0, 0, 128 ) );
				break;
			}
		case NB_BACKGROUND_BLUE:
			{
				m_pBackground->SetVisible( true );
				m_pBackgroundImage->SetVisible( false );
				m_pBackground->SetBgColor( Color( 16, 32, 46, 230 ) );
				break;
			}
		case NB_BACKGROUND_IMAGE:
			{
				m_pBackground->SetVisible( false );
				m_pBackgroundImage->SetVisible( true );
				break;
			}

		case NB_BACKGROUND_NONE:
			{
				m_pBackground->SetVisible( false );
				m_pBackgroundImage->SetVisible( false );
			}
	}

	m_pTopBar->SetVisible( m_bHeaderEnabled );
	m_pTopBarLine->SetVisible( m_bHeaderEnabled );
	m_pBottomBar->SetVisible( m_bFooterEnabled );
	m_pBottomBarLine->SetVisible( m_bFooterEnabled );
	m_pGradientBar->SetVisible( m_bGradientBarEnabled );
}

void CNB_Header_Footer::PerformLayout()
{
	BaseClass::PerformLayout();

	m_pGradientBar->SetBounds( 0, YRES( m_nGradientBarY ), ScreenWidth(), YRES( m_nGradientBarHeight ) );
}

void CNB_Header_Footer::OnThink()
{
	BaseClass::OnThink();
}

void CNB_Header_Footer::SetTitle( const char *pszTitle )
{
	m_pTitle->SetText( pszTitle );
}

void CNB_Header_Footer::SetTitle( wchar_t *pwszTitle )
{
	m_pTitle->SetText( pwszTitle );
}

void CNB_Header_Footer::SetHeaderEnabled( bool bEnabled )
{
	m_pTopBar->SetVisible( bEnabled );
	m_pTopBarLine->SetVisible( bEnabled );
	m_bHeaderEnabled = bEnabled;
}

void CNB_Header_Footer::SetFooterEnabled( bool bEnabled )
{
	m_pBottomBar->SetVisible( bEnabled );
	m_pBottomBarLine->SetVisible( bEnabled );
	m_bFooterEnabled = bEnabled;
}

void CNB_Header_Footer::SetGradientBarEnabled( bool bEnabled )
{
	m_pGradientBar->SetVisible( bEnabled );
	m_bGradientBarEnabled = bEnabled;
}

void CNB_Header_Footer::SetGradientBarPos( int nY, int nHeight )
{
	m_nGradientBarY = nY;
	m_nGradientBarHeight = nHeight;
	m_pGradientBar->SetBounds( 0, YRES( m_nGradientBarY ), ScreenWidth(), YRES( m_nGradientBarHeight ) );
}

void CNB_Header_Footer::SetTitleStyle( NB_Title_Style nTitleStyle )
{
	m_nTitleStyle = nTitleStyle;
	InvalidateLayout( false, true );
}

void CNB_Header_Footer::SetBackgroundStyle( NB_Background_Style nBackgroundStyle )
{
	m_nBackgroundStyle = nBackgroundStyle;
	InvalidateLayout( false, true );
}

void CNB_Header_Footer::SetMovieEnabled( bool bMovieEnabled )
{
	m_bMovieEnabled = bMovieEnabled;
	InvalidateLayout( false, true );
}

void CNB_Header_Footer::PaintBackground()
{
	// test of gradient header/footer
	/*
	int nScreenWidth = GetWide();
	int nScreenHeight = GetTall();
	int iHalfWide = nScreenWidth * 0.5f;
	int nBarHeight = YRES( 22 );

	//surface()->DrawSetColor( Color( 16, 32, 46, 230 ) );
	surface()->DrawSetColor( Color( 0, 0, 0, 230 ) );
	surface()->DrawFilledRect( 0, 0, nScreenWidth, nScreenHeight );

	if ( m_bHeaderEnabled )
	{
		surface()->DrawSetColor( Color( 19, 35, 65, 255 ) );
		surface()->DrawFilledRect( 0, 0, nScreenWidth, nBarHeight );

		surface()->DrawSetColor( Color( 35, 61, 87, 255 ) );
		surface()->DrawFilledRectFade( iHalfWide, 0, iHalfWide + YRES( 320 ), nBarHeight, 255, 0, true );
		surface()->DrawFilledRectFade( iHalfWide - YRES( 320 ), 0, iHalfWide, nBarHeight, 0, 255, true );
	}

	if ( m_bFooterEnabled )
	{
		surface()->DrawSetColor( Color( 19, 35, 65, 255 ) );
		surface()->DrawFilledRect( 0, nScreenHeight - nBarHeight, nScreenWidth, nScreenHeight );

		surface()->DrawSetColor( Color( 35, 61, 87, 255 ) );
		surface()->DrawFilledRectFade( iHalfWide, nScreenHeight - nBarHeight, iHalfWide + YRES( 320 ), nScreenHeight, 255, 0, true );
		surface()->DrawFilledRectFade( iHalfWide - YRES( 320 ), nScreenHeight - nBarHeight, iHalfWide, nScreenHeight, 0, 255, true );
	}
	*/
}

// =================

CNB_Gradient_Bar::CNB_Gradient_Bar( vgui::Panel *parent, const char *name ) : BaseClass( parent, name )
{
}

void CNB_Gradient_Bar::PaintBackground()
{
	int wide, tall;
	GetSize( wide, tall );

	int y = 0;
	int iHalfWide = wide * 0.5f;

	float flAlpha = 200.0f / 255.0f;

	// fill bar background
	vgui::surface()->DrawSetColor( Color( 0, 0, 0, 255 * flAlpha ) );
	vgui::surface()->DrawFilledRect( 0, y, wide, y + tall );

	vgui::surface()->DrawSetColor( Color( 53, 86, 117, 255 * flAlpha ) );

	int nBarPosY = y + YRES( 4 );
	int nBarHeight = tall - YRES( 8 );
	vgui::surface()->DrawFilledRectFade( iHalfWide, nBarPosY, wide, nBarPosY + nBarHeight, 255, 0, true );
	vgui::surface()->DrawFilledRectFade( 0, nBarPosY, iHalfWide, nBarPosY + nBarHeight, 0, 255, true );
	// draw highlights
	nBarHeight = YRES( 2 );
	nBarPosY = y;
	vgui::surface()->DrawSetColor( Color( 97, 210, 255, 255 * flAlpha ) );
	vgui::surface()->DrawFilledRectFade( iHalfWide, nBarPosY, wide, nBarPosY + nBarHeight, 255, 0, true );
	vgui::surface()->DrawFilledRectFade( 0, nBarPosY, iHalfWide, nBarPosY + nBarHeight, 0, 255, true );

	nBarPosY = y + tall - YRES( 2 );
	vgui::surface()->DrawFilledRectFade( iHalfWide, nBarPosY, wide, nBarPosY + nBarHeight, 255, 0, true );
	vgui::surface()->DrawFilledRectFade( 0, nBarPosY, iHalfWide, nBarPosY + nBarHeight, 0, 255, true );
}
