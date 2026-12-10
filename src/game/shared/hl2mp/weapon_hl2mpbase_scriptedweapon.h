//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================//

#include "weapon_hl2mpbasehlmpcombatweapon.h"
#include "luamanager.h"

#ifndef BASEHLCOMBATWEAPON_H
#define BASEHLCOMBATWEAPON_H
#ifdef _WIN32
#pragma once
#endif

#if defined( CLIENT_DLL )
	#define CHL2MPScriptedWeapon C_HL2MPScriptedWeapon
#endif

//=========================================================
// Scripted weapon base class
//=========================================================
class CHL2MPScriptedWeapon : public CBaseHL2MPCombatWeapon
{
public:
	DECLARE_CLASS( CHL2MPScriptedWeapon, CWeaponHL2MPBase );
	DECLARE_DATADESC();

	CHL2MPScriptedWeapon();
	~CHL2MPScriptedWeapon();

#ifndef CLIENT_DLL
	virtual	int	ObjectCaps(void);
#endif 

#ifdef LUA_SDK
	virtual void SetupRefTable(lua_State* L);
	bool m_bInitialized;

	bool IsValid(void) const
	{
		return m_bInitialized;
	}

	/// <summary>
	/// We usually want the scripted weapon to be fully initialized before we can call any of its methods.
	/// Especially NetworkVar methods need to have been installed before they're used.
	/// </summary>
	/// <param name="pWeapon"></param>
	/// <returns></returns>
	static bool IsValidWeapon(CBaseCombatWeapon* pWeapon)
	{
		CHL2MPScriptedWeapon* pScriptedWeapon = dynamic_cast<CHL2MPScriptedWeapon*>(pWeapon);

		if (pScriptedWeapon)
		{
			return pScriptedWeapon->IsValid();
		}

		return pWeapon != NULL;
	}

	//virtual void Remove() OVERRIDE;
	virtual void Remove();
#endif

	bool			IsScripted( void ) const { return true; }
	
	DECLARE_NETWORKCLASS(); 
	DECLARE_PREDICTABLE();
	// DECLARE_ACTTABLE();

	acttable_t m_acttable[LUA_MAX_WEAPON_ACTIVITIES];
	acttable_t *ActivityList( void );
	int ActivityListCount( void );

	void			Precache( void );
	void			InitScriptedWeapon( void );

	void	PrimaryAttack( void );
	void	SecondaryAttack( void );

	// Firing animations
	virtual Activity		GetDrawActivity( void );

	// Default calls through to m_hOwner, but plasma weapons can override and shoot projectiles here.
	virtual void	ItemPostFrame( void );
#ifdef LUA_SDK
	// Srcbox: reads SWEP.Primary.Automatic / SWEP.Secondary.Automatic (they can change at runtime)
	bool			LuaIsAutomatic( bool bPrimary );
#endif
	virtual void	ItemBusyFrame( void );
#if defined( LUA_SDK ) && !defined( CLIENT_DLL )
	// Srcbox: puts SWEP.ViewModel on the viewmodel when the Lua changes it after deploying
	void			SrcboxRefreshViewModel( void );
#endif
	virtual void	FireBullets( const FireBulletsInfo_t &info );
	virtual bool	Reload();
	
	virtual bool	Deploy( void );
	virtual bool	Holster( CBaseCombatWeapon *pSwitchingTo );

#ifdef CLIENT_DLL
	virtual void	OnDataChanged( DataUpdateType_t updateType );
	virtual const char *GetScriptedClassname( void );
#ifdef LUA_SDK
	// Srcbox: SWEP:Think clientside when prediction isn't calling it ( singleplayer )
	virtual void	ClientThink( void );
	float			m_flSrcboxLastPredictedThink;
#endif
#endif

	virtual const Vector &GetBulletSpread( void );

public:

	// Weapon info accessors for data in the weapon's data file
	CHL2MPSWeaponInfo *m_pLuaWeaponInfo;
	virtual const FileWeaponInfo_t	&GetWpnData( void ) const;
	virtual const char		*GetViewModel( int viewmodelindex = 0 ) const;
	virtual const char		*GetWorldModel( void ) const;
	virtual const char		*GetAnimPrefix( void ) const;
	virtual int				GetMaxClip1( void ) const;
	virtual int				GetMaxClip2( void ) const;
	virtual int				GetDefaultClip1( void ) const;
	virtual int				GetDefaultClip2( void ) const;
	virtual int				GetWeight( void ) const;
	virtual bool			AllowsAutoSwitchTo( void ) const;
	virtual bool			AllowsAutoSwitchFrom( void ) const;
	virtual int				GetWeaponFlags( void ) const;
	virtual int				GetSlot( void ) const;
	virtual int				GetPosition( void ) const;
	virtual char const		*GetPrintName( void ) const;
	bool					IsMeleeWeapon() const;

public:
// Server Only Methods
#if !defined( CLIENT_DLL )

	virtual int				CapabilitiesGet( void );

// Client only methods
#else

	// Returns the aiment render origin + angles
	virtual int				DrawModel( int flags );

#endif // End client-only methods

private:
	
	CHL2MPScriptedWeapon( const CHL2MPScriptedWeapon & );

	CNetworkString( m_iScriptedClassname, MAX_WEAPON_STRING );

};

void RegisterScriptedWeapon( const char *szClassname );
void ResetWeaponFactoryDatabase( void );

#endif // BASEHLCOMBATWEAPON_H
