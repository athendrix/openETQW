// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game "window": Valhalla's display, whose size the host decides (vh_public.h).

#include "../../framework/precompiled.h"
#pragma hdrstop

#include <SDL3/SDL.h>
#include <valhalla.h>

#include "sys_local.h"
#include "sys_render.h"
#include "../../renderer/VulkanBackend.h"
#include "vh_public.h"

void Sys_UpdateSDLTextInput( void );
void Com_SetNativeVideoMode( int width, int height );

namespace {

// the display can't change from here: the player's launcher does that
void VidRestart_f( const idCmdArgs& ) {
}

class idRenderContextValhalla : public idRenderContext {
public:
	virtual bool Create( const idRenderContextParms& p ) override { parms = p; return true; }
	virtual void Destroy( void ) override {}
	virtual bool MakeCurrent( dcHandle_t = NULL ) override { return true; }
	virtual bool IsValid( void ) const override { return true; }
	virtual void SetAdditionalDefaultState( void ) override {}
	virtual void ShowContext( void ) const override {}
};

class id3DContextValhalla : public id3DContext {
public:
	id3DContextValhalla() : open( false ) {
		memset( &gameWindowParms, 0, sizeof( gameWindowParms ) );
		memset( &monitor, 0, sizeof( monitor ) );
	}

	virtual void InitContext( const glimpParms_t& parms ) override {
		if ( !R_UseVulkanBackend() ) {
			common->FatalError( "The Valhalla build could not start its WebGPU renderer (see above), and has no OpenGL; r_renderAPI must not be opengl" );
		}
		gameWindowParms = parms;
		EnumerateMonitors();
		gameWindowParms.width = monitor.monitor.w;
		gameWindowParms.height = monitor.monitor.h;
		gameWindowParms.fullScreen = true;
		idRenderContextParms rcParms;
		rcParms.width = gameWindowParms.width;
		rcParms.height = gameWindowParms.height;
		rcParms.isGameContext = true;
		renderContext.Create( rcParms );
		if ( !open ) {
			cmdSystem->AddCommand( "vid_restart", VidRestart_f, CMD_FL_RENDERER, "does nothing here: Valhalla decides the display's size" );
		}
		open = true;
		Sys_UpdateSDLTextInput();
		sys->Mouse().GrabCursor( true );
		common->Printf( "Valhalla display: %dx%d\n", gameWindowParms.width, gameWindowParms.height );
	}

	virtual void Shutdown() override { open = false; }
	virtual void RecreateContext( const glimpParms_t& parms ) override { InitContext( parms ); }
	virtual dcHandle_t GetGameWindow() override { return reinterpret_cast< dcHandle_t >( Window() ); }
	virtual wndHandle_t GetGameWindowHandle() override { return reinterpret_cast< wndHandle_t >( Window() ); }
	virtual idRenderContext* GetGameRenderContext() override { return &renderContext; }
	virtual idRenderContext* GetCurrentRenderContext() override { return &renderContext; }

	virtual bool SetGameWindowParms( const glimpParms_t& parms ) override {
		const int width = gameWindowParms.width, height = gameWindowParms.height;
		gameWindowParms = parms;
		if ( open ) {
			gameWindowParms.width = width;
			gameWindowParms.height = height;
		}
		return true;
	}
	virtual const glimpParms_t& GetGameWindowParms() const override { return gameWindowParms; }

	virtual void SetPixelFormat( dcHandle_t ) override {}
	virtual GLExtension_t ExtensionPointer( const char* ) override { return NULL; }
	virtual void ShowGameWindow() override {}
	virtual void HideGameWindow() override {}
	virtual bool IsFullscreen() override { return true; }
	virtual bool IsMinimized() override { return false; }
	virtual void WindowSizeDragged( int width, int height ) override {
		gameWindowParms.width = width;
		gameWindowParms.height = height;
	}
	virtual bool MakeCurrent( dcHandle_t ) override { return true; }
	virtual bool ReleaseCurrent( dcHandle_t ) override { return true; }
	virtual void ReleaseContext( dcHandle_t ) override {}
	virtual void SwapBuffers() override {}
	virtual void SetGamma( unsigned short[ 256 ], unsigned short[ 256 ], unsigned short[ 256 ] ) override {}
	virtual bool IsDisplayModeAvailable( int, int ) override { return true; }
	virtual int GetNumMSAAModes() const override { return 1; }
	virtual const char* GetMSAAMode( int, int& val ) const override { val = 0; return "Off"; }
	virtual bool IsMSAACountAvailable( int ) const override { return true; }
	virtual int GetNumMonitors() const override { return 1; }
	virtual const monitorInfo_t& GetMonitor( int ) const override { return monitor; }
	virtual const monitorInfo_t& GetPrimaryMonitor() const override { return monitor; }

	virtual void ConstrainToPrimaryMonitor( int& width, int& height ) override {
		EnumerateMonitors();
		width = monitor.monitor.w;
		height = monitor.monitor.h;
	}

	virtual void EnumerateMonitors() override {
		int width = VH_LOGICAL_WIDTH, height = VH_LOGICAL_HEIGHT;
		SDL_GetWindowSize( NULL, &width, &height );
		monitor.monitor.x = monitor.monitor.y = 0;
		monitor.monitor.w = width;
		monitor.monitor.h = height;
		monitor.workArea = monitor.monitor;
		monitor.primary = true;
		if ( common != NULL ) {
			Com_SetNativeVideoMode( width, height );
		}
	}

	SDL_Window* Window() { return open ? reinterpret_cast< SDL_Window* >( this ) : NULL; }

private:
	bool					open;
	idRenderContextValhalla	renderContext;
	glimpParms_t			gameWindowParms;
	monitorInfo_t			monitor;
};

id3DContextValhalla sys3DLocal;

} // namespace

id3DContext* sys3D = &sys3DLocal;

SDL_Window* Sys_GetGameSDLWindow( void ) {
	return sys3DLocal.Window();
}

SDL_Window* VH_Window( void ) {
	return sys3DLocal.Window();
}
