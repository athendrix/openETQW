// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef __VH_SESSION_H__
#define __VH_SESSION_H__

#include <stdint.h>

#include "vh_match.h"

/*
vh_session.cpp is compiled once per ROM module, for its place in a Valhalla session:

  VH_SESSION_SERVER   the game's logic, one per match, on the host's device; no picture or sound
  VH_SESSION_CLIENT   one player's picture, sound and input
  neither             a ROM of one module, which has nobody to talk to

It holds that module's entry points and carries the engine's packets (vh_net.cpp) between the
two. It includes no engine header, so the engine's objects are the same in every module.
*/

#define VH_SESSION_SEATS	24		// features.max_players in valhalla/rom-session/manifest.toml, and si_maxPlayers

// a packet's other end: for the server a player's seat, how many players sat there before
// (so a newcomer has another address), and the port on that player's side
struct vhPeer_t {
	int			seat;
	int			generation;
	uint16_t	port;
};

enum vhSession_t {
	VH_SESSION_NONE,
	VH_SESSION_IS_SERVER,
	VH_SESSION_IS_CLIENT
};
vhSession_t	VH_Session( void );
// the next packet, whichever peer it is from; a client names the port it reads
bool		VH_SessionReceive( vhPeer_t& peer, void* data, int& size, int maxSize );
void		VH_SessionSend( const vhPeer_t& peer, const void* data, int size );

// a server asks: is the player who had this address still there?
bool		VH_SessionPresent( const vhPeer_t& peer );

// a server asks: Valhalla's rank of the player in a seat, 0 for a player up to 4 for the owner
int			VH_SessionRank( int seat );

// the seat this module's player sits in
int			VH_SessionSeat( void );
// the host's settings for the match; false if this module is not a session's server
bool		VH_SessionMatch( vhMatch_t& match );
bool		VH_SessionMatchChanged( void );

void		VH_StillLoading( void );

// vh_main.cpp: what the entry points run
void		VH_Init( void );
void		VH_Update( void );
void		VH_Render( void );

#endif /* !__VH_SESSION_H__ */
