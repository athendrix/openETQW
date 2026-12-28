// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef __SYS_VALHALLA_H__
#define __SYS_VALHALLA_H__

/*
The Valhalla platform layer: openETQW as a WebAssembly ROM (valhalla/README.md).

One module holds the engine and the game. Valhalla calls it; it never blocks, has one
thread, no sockets, no dynamic libraries, and reaches the machine only through Valhalla's
guest ABI (valhalla.h) and WASI files:

  /assets   the player's copy of the game, bound to the engine ROM (fs_basepath)
  /engine   the engine's own content, base/vkprogs (fs_cdpath)
  /save     configs, logs and saves, in the ROM's writable save layer (fs_savepath)

vh_main.cpp   entry points, clock, printing, quitting, system information
vh_files.cpp  folders and file lists, and the statically linked game module
vh_net.cpp    idPort: no sockets, packets go through the session
vh_session.cpp  the module's place in a session: its entry points, and the packets' way
vh_glimp.cpp  the "window": Valhalla's display
vh_sdl.cpp    keyboard, mouse and gamepad, as the SDL names the engine's input code uses
vh_vulkan.cpp the Vulkan the renderer uses, on Valhalla's WebGPU
vh_rendertest.cpp  a test scene that needs no retail data
vh_sound.cpp  the mixer's output
*/

#define VH_ROOT_DATA	"/assets"
#define VH_ROOT_ENGINE	"/engine"
#define VH_ROOT_SAVE	"/save"

// which of Valhalla's calls is running: some imports trap outside their phase
enum vhPhase_t {
	VH_PHASE_INIT,
	VH_PHASE_UPDATE,
	VH_PHASE_RENDER
};
extern vhPhase_t vh_phase;

// the manifest's display.logical_size: the pointer's units and the size of the first frame
#define VH_LOGICAL_WIDTH	1280
#define VH_LOGICAL_HEIGHT	720

// vh_sdl.cpp: this update's devices, as events for the engine's next frame
void	VH_SampleInput( void );
void	VH_SetFrameSize( int width, int height );
// vh_glimp.cpp: the game window, NULL before the renderer opens it
struct SDL_Window;
SDL_Window* VH_Window( void );
// vh_rendertest.cpp: a scene to draw when the game can't start, if asked for
bool	VH_RenderTestWanted( void );
void	VH_RenderTestFrame( void );

// vh_net.cpp: where a client finds its session's server
netadr_t VH_ServerAddress( void );
// false when the player behind an address has left the session
bool	VH_ClientPresent( const netadr_t& address );

// vh_session.cpp: Valhalla stops a call that takes over 10 seconds, unless it says every so often
// that it is loading; said here for each file opened, each megabyte read and each pipeline made
void	VH_StillLoading( void );
// vh_main.cpp: true while a player's half of a session has no map yet
bool	VH_JoiningMatch( void );
// a map load holds the picture still, so the frame before it draws a loading
// screen. True: the command was put off to the next frame
bool	VH_LoadNextFrame( const idCmdArgs& args );
bool	VH_LoadComing( void );

// vh_sound.cpp: mixes as much sound as the host will take
void	VH_SoundFrame( void );

#endif /* !__SYS_VALHALLA_H__ */
