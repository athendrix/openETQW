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
vh_net.cpp    idPort: no sockets (see the file)
vh_glimp.cpp  the "window": Valhalla's display
vh_input.cpp  keyboard, mouse and gamepad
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

// vh_input.cpp: this tick's devices as engine events, sent to the engine's next pump
void	VH_SampleInput( void );
void	VH_QueueInputEvents( void );
// vh_sound.cpp: mixes as much sound as the host will take
void	VH_SoundFrame( void );

#endif /* !__SYS_VALHALLA_H__ */
