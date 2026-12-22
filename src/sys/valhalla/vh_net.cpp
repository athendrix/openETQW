// SPDX-License-Identifier: GPL-3.0-or-later
//
// Networking of a Valhalla ROM. A ROM has no sockets: playing together goes through
// Valhalla's sessions, which the single-module ROM does not use. A listen server's own
// player talks to it in memory (idAsyncServer's local client), so singleplayer with
// bots needs nothing from here; a port opens, sends nowhere and receives nothing.

#include "../../framework/precompiled.h"
#pragma hdrstop

#include "sys_local.h"
#include "../LocalSubnets.h"
#include "../NetAddress.h"
#include "../../sdnet/Dht.h"
#include "vh_public.h"

idCVar net_ip( "net_ip", "localhost", CVAR_SYSTEM, "local IP address" );
idCVar net_port( "net_port", "0", CVAR_SYSTEM | CVAR_INTEGER, "local IP port number" );
idCVar net_ipv6( "net_ipv6", "0", CVAR_SYSTEM | CVAR_BOOL | CVAR_NOCHEAT, "unused in a Valhalla ROM" );

idPort::idPort() {
	netSocket = 0;
	netSocket6 = 0;
	memset( &bound_to, 0, sizeof( bound_to ) );
	packetsRead = 0;
	bytesRead = 0;
	packetsWritten = 0;
	bytesWritten = 0;
	silent = false;
}

idPort::~idPort() {
	Close();
}

void idPort::Close() {
	netSocket = 0;
	memset( &bound_to, 0, sizeof( bound_to ) );
}

bool idPort::InitForPort( int portNumber ) {
	static int nextFree = 49152;
	Close();
	netSocket = 1;
	bound_to.type = NA_LOOPBACK;
	bound_to.port = static_cast< unsigned short >( portNumber == PORT_ANY || portNumber <= 0 ? nextFree++ : portNumber );
	return true;
}

bool idPort::GetPacket( netadr_t&, void*, int& size, int ) {
	size = 0;
	return false;
}

bool idPort::GetPacketBlocking( netadr_t&, void*, int& size, int, int timeout ) {
	size = 0;
	Sys_Sleep( timeout );
	return false;
}

void idPort::SendPacket( const netadr_t, const void*, int size ) {
	packetsWritten++;
	bytesWritten += size;
}

bool Sys_StringToNetAdr( const char* s, netadr_t* a, bool ) {
	if ( s == NULL || a == NULL || s[ 0 ] == '\0' ) {
		return false;
	}
	memset( a, 0, sizeof( *a ) );
	char host[ 256 ];
	int port = 0;
	if ( !NA_SplitHostPort( s, host, sizeof( host ), &port ) ) {
		return false;
	}
	a->port = static_cast< unsigned short >( port );
	if ( idStr::Icmp( host, "localhost" ) == 0 || idStr::Icmp( host, "127.0.0.1" ) == 0 ) {
		a->type = NA_LOOPBACK;
		return true;
	}
	// "a.b.c.d" and IPv6 text, for bans and favorites a profile may hold; no names (no DNS)
	uint8_t ip6[ 16 ];
	char mapped[ 270 ];
	idStr::snPrintf( mapped, sizeof( mapped ), strchr( host, ':' ) != NULL ? "%s" : "::ffff:%s", host );
	if ( !NA_ParseIPv6( mapped, ip6 ) ) {
		return false;
	}
	if ( NA_IsV4Mapped( ip6 ) ) {
		a->type = NA_IP;
		memcpy( a->ip, ip6 + 12, 4 );
	} else {
		a->type = NA_IP6;
		memcpy( a->ip6, ip6, 16 );
		NA_Key32( ip6, a->ip );
	}
	return true;
}

const char *Sys_NetAdrToString( const netadr_t& a ) {
	static char s[ 4 ][ 80 ];
	static int index = 0;
	index = ( index + 1 ) & 3;

	if ( a.type == NA_LOOPBACK ) {
		idStr::snPrintf( s[ index ], sizeof( s[ index ] ), "localhost:%i", a.port );
	} else if ( a.type == NA_IP || a.type == NA_BROADCAST ) {
		idStr::snPrintf( s[ index ], sizeof( s[ index ] ), "%i.%i.%i.%i:%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3], a.port );
	} else if ( a.type == NA_IP6 ) {
		char text[ 48 ];
		NA_FormatIPv6( a.ip6, text, sizeof( text ) );
		if ( a.scope != 0 ) {
			idStr::snPrintf( s[ index ], sizeof( s[ index ] ), "[%s%%%u]:%i", text, a.scope, a.port );
		} else {
			idStr::snPrintf( s[ index ], sizeof( s[ index ] ), "[%s]:%i", text, a.port );
		}
	} else {
		idStr::snPrintf( s[ index ], sizeof( s[ index ] ), "bad_address" );
	}
	return s[ index ];
}

bool Sys_NetAdrToHostName( const netadr_t& a, char** s ) {
	return false;
}

bool Sys_IsLANAddress( const netadr_t& a ) {
	if ( a.type == NA_LOOPBACK ) {
		return true;
	}
	if ( a.type == NA_IP6 ) {
		return NA_IsLANIPv6( a.ip6 );
	}
	if ( a.type != NA_IP ) {
		return false;
	}
	if ( a.ip[0] == 10 ) return true;
	if ( a.ip[0] == 172 && ( a.ip[1] >= 16 && a.ip[1] <= 31 ) ) return true;
	if ( a.ip[0] == 192 && a.ip[1] == 168 ) return true;
	if ( a.ip[0] == 127 ) return true;
	return false;
}

// "localhost" and "127.0.0.1" parse to NA_LOOPBACK, but packets from the local
// host arrive as NA_IP 127.x (received addresses are always NA_IP): the same
// machine either way.  Without this, "connect localhost" never matched the
// server's replies.
static bool Net_IsLocalHost( const netadr_t& a ) {
	return a.type == NA_LOOPBACK || ( a.type == NA_IP && a.ip[0] == 127 ) || ( a.type == NA_IP6 && NA_IsLoopbackIPv6( a.ip6 ) );
}

bool Sys_CompareNetAdrBase( const netadr_t& a, const netadr_t& b ) {
	if ( a.type == NA_LOOPBACK || b.type == NA_LOOPBACK ) {
		return Net_IsLocalHost( a ) && Net_IsLocalHost( b );
	}
	if ( a.type != b.type ) {
		return false;
	}
	if ( a.type == NA_IP6 ) {
		return memcmp( a.ip6, b.ip6, 16 ) == 0 && a.scope == b.scope;
	}
	return ( memcmp( a.ip, b.ip, 4 ) == 0 );
}

int Sys_GetLocalIPCount( void ) {
	return 1;
}

const char* Sys_GetLocalIP( int ) {
	return "127.0.0.1";
}

int Sys_GetLocalSubnets( lanSubnet_t*, int ) {
	return 0;
}

int Sys_GetLocalIPv6( localAddress6_t*, int ) {
	return 0;
}

void Sys_InitNetworking( void ) {
}

void Sys_ShutdownNetworking( void ) {
}

bool Sys_GetHTTPProxyAddress( char[ MAX_PROXY_LENGTH ] ) {
	return false;
}

// the DHT needs sockets (sdnet/Dht.cpp is not in the ROM)
bool DHT_Start( idPort* ) {
	return false;
}

void DHT_Stop( idPort* ) {
}

bool DHT_RunningOn( const idPort* ) {
	return false;
}

bool DHT_Running( void ) {
	return false;
}

bool DHT_IsPacket( const void*, int ) {
	return false;
}

void DHT_Input( const netadr_t&, const void*, int ) {
}

void DHT_Frame( void ) {
}

void DHT_SetAnnouncePort( int ) {
}

void DHT_Search( void ) {
}

void DHT_SetPeerFunc( dhtPeerFunc_t ) {
}

void DHT_AddNode( const netadr_t& ) {
}

void DHT_RegisterCommands( void ) {
}
