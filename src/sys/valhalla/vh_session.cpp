// SPDX-License-Identifier: GPL-3.0-or-later
//
// A module's entry points and its end of a Valhalla session (vh_session.h).

#include <valhalla.h>

#include "vh_packets.h"
#include "vh_session.h"

void VH_StillLoading( void ) {
	vh_loading( 0 );
}

#if defined( VH_SESSION_SERVER )

namespace {

struct seat_t {
	bool				active = false;
	int					generation = 0;
	vhPacketSender		sender;
	vhPacketReceiver	receiver;
};
seat_t seats[ VH_SESSION_SEATS ];
int nextSeat = 0;		// whose packets are read first: takes turns

void ReadCommands( void ) {
	for ( int i = 0; i < VH_SESSION_SEATS; i++ ) {
		seat_t& seat = seats[ i ];
		const bool active = vh_player_active( i ) == 1;
		const int generation = active ? vh_player_generation( i ) : seat.generation;
		if ( active != seat.active || generation != seat.generation ) {
			seat = seat_t();
			seat.active = active;
			seat.generation = generation;
		}
		if ( !active ) {
			continue;
		}
		uint8_t message[ VH_MESSAGE_SIZE ];
		const int size = vh_command( i, message, sizeof( message ) );
		if ( size > 0 && size <= VH_MESSAGE_SIZE ) {
			seat.receiver.Message( message, size );
		}
	}
}

void SendEvents( void ) {
	for ( int i = 0; i < VH_SESSION_SEATS; i++ ) {
		seat_t& seat = seats[ i ];
		uint8_t message[ VH_MESSAGE_SIZE ];
		if ( seat.active ) {
			// Everything travels in events, but Valhalla sends a joining player's commands
			// empty until a first view has reached them: this one only says "go ahead".
			const uint8_t ready = 1;
			vh_view_publish( i, &ready, sizeof( ready ) );
		}
		for ( int sent = 0; seat.active && sent < 32; sent++ ) {	// each seat's share of a tick
			const size_t size = seat.sender.Message( message );
			if ( size == 0 ) {
				break;
			}
			if ( vh_event_send( i, message, size ) != 0 ) {
				seat.sender.Repeat();
				break;
			}
		}
	}
}

} // namespace

vhSession_t VH_Session( void ) {
	return VH_SESSION_IS_SERVER;
}

bool VH_SessionReceive( vhPeer_t& peer, void* data, int& size, int maxSize ) {
	for ( int i = 0; i < VH_SESSION_SEATS; i++ ) {
		const int index = ( nextSeat + i ) % VH_SESSION_SEATS;
		vhPacket_t packet;
		while ( seats[ index ].receiver.Pop( packet ) ) {
			if ( static_cast< int >( packet.data.size() ) > maxSize ) {
				continue;
			}
			peer.seat = index;
			peer.generation = seats[ index ].generation & 0xff;
			peer.port = packet.port;
			size = static_cast< int >( packet.data.size() );
			memcpy( data, packet.data.data(), size );
			nextSeat = ( index + 1 ) % VH_SESSION_SEATS;
			return true;
		}
	}
	return false;
}

void VH_SessionSend( const vhPeer_t& peer, const void* data, int size ) {
	if ( peer.seat < 0 || peer.seat >= VH_SESSION_SEATS || size <= 0 ) {
		return;
	}
	seat_t& seat = seats[ peer.seat ];
	if ( seat.active && ( seat.generation & 0xff ) == peer.generation ) {
		seat.sender.Push( peer.port, data, size );
	}
}

bool VH_SessionPresent( const vhPeer_t& peer ) {
	return peer.seat >= 0 && peer.seat < VH_SESSION_SEATS && seats[ peer.seat ].active &&
		( seats[ peer.seat ].generation & 0xff ) == peer.generation;
}

int VH_SessionRank( int seat ) {
	return seat >= 0 && seat < VH_SESSION_SEATS && seats[ seat ].active ? vh_player_rank( seat ) : 0;
}

int VH_SessionSeat( void ) {
	return -1;
}

bool VH_SessionMatch( vhMatch_t& match ) {
	match.map = vh_setting_enum( "map", match.map );
	match.mode = vh_setting_enum( "mode", match.mode );
	match.fill = static_cast< int >( vh_setting_int( "fill", match.fill ) );
	match.skill = vh_setting_enum( "bot_skill", match.skill );
	match.timeLimit = static_cast< int >( vh_setting_int( "time_limit", match.timeLimit ) );
	match.teamDamage = vh_setting_bool( "team_damage", match.teamDamage ) != 0;
	return true;
}

bool VH_SessionMatchChanged( void ) {
	return vh_settings_changed() == 1;
}

extern "C" VH_EXPORT( valhalla_server_init ) void valhalla_server_init( void ) {
	VH_Init();
}

extern "C" VH_EXPORT( valhalla_server_tick ) void valhalla_server_tick( void ) {
	ReadCommands();
	VH_Update();
	SendEvents();
}

#else

bool VH_SessionPresent( const vhPeer_t& ) {
	return true;
}

int VH_SessionRank( int ) {
	return 0;
}

bool VH_SessionMatch( vhMatch_t& ) {
	return false;
}

bool VH_SessionMatchChanged( void ) {
	return false;
}

#if defined( VH_SESSION_CLIENT )

int VH_SessionSeat( void ) {
	return vh_session_player();
}

namespace {
vhPacketSender sender;
vhPacketReceiver receiver;
uint16_t gamePort = 0;		// the port that talks to the server; the browser's must not read its packets
}

vhSession_t VH_Session( void ) {
	return VH_SESSION_IS_CLIENT;
}

bool VH_SessionReceive( vhPeer_t& peer, void* data, int& size, int maxSize ) {
	vhPacket_t packet;
	while ( peer.port == gamePort && receiver.Pop( packet ) ) {
		if ( packet.port != peer.port || static_cast< int >( packet.data.size() ) > maxSize ) {
			continue;
		}
		size = static_cast< int >( packet.data.size() );
		memcpy( data, packet.data.data(), size );
		return true;
	}
	return false;
}

void VH_SessionSend( const vhPeer_t& peer, const void* data, int size ) {
	if ( size > 0 ) {
		gamePort = peer.port;
		sender.Push( peer.port, data, size );
	}
}

#else

int VH_SessionSeat( void ) {
	return 0;
}

vhSession_t VH_Session( void ) {
	return VH_SESSION_NONE;
}

bool VH_SessionReceive( vhPeer_t&, void*, int&, int ) {
	return false;
}

void VH_SessionSend( const vhPeer_t&, const void*, int ) {
}

#endif

extern "C" VH_EXPORT( valhalla_init ) void valhalla_init( void ) {
	VH_Init();
}

extern "C" VH_EXPORT( valhalla_update ) void valhalla_update( void ) {
#if defined( VH_SESSION_CLIENT )
	uint8_t message[ VH_MESSAGE_SIZE ];
	int size;
	while ( ( size = vh_event_recv( message, sizeof( message ) ) ) >= 0 ) {
		if ( size <= VH_MESSAGE_SIZE ) {
			receiver.Message( message, size );
		}
	}
#endif
	VH_Update();
#if defined( VH_SESSION_CLIENT )
	if ( vh_view_read( NULL, 0 ) >= 0 ) {	// before the first view a command would be lost (SendEvents)
		const size_t length = sender.Message( message );	// what the last frame sent
		if ( length > 0 ) {
			vh_command_send( message, length );
		}
	}
#endif
}

extern "C" VH_EXPORT( valhalla_render ) void valhalla_render( void ) {
#if defined( VH_HEADLESS )
	// a server on its own has no picture: a black frame, so the host has one to show
	static uint32_t black[ 64 * 36 ];
	for ( int i = 0; i < 64 * 36; i++ ) {
		black[ i ] = 0xff000000u;
	}
	vh_fb_present( black, 64, 36 );
#else
	VH_Render();
#endif
}

#endif
