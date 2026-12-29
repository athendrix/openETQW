// SPDX-License-Identifier: GPL-3.0-or-later
//
// openETQW as a Valhalla ROM: entry points, clock, printing and quitting (vh_public.h).

#include "../../framework/precompiled.h"
#pragma hdrstop

#include <exception>
#include <locale.h>
#include <string>
#include <time.h>
#include <vector>

#include <valhalla.h>

#include "sys_local.h"
#include "../../framework/async/AsyncNetwork.h"
#include "vh_camera.h"
#include "vh_name.h"
#include "vh_public.h"
#include "vh_session.h"
#if !defined( ID_DEDICATED )
#include "../../renderer/megatexture/megatexturetileloader.h"
#endif

extern "C" void __wasm_call_ctors( void );

vhPhase_t vh_phase = VH_PHASE_INIT;

void Sys_VPrintf( const char* msg, va_list arg );

/*
===============================================================================

	Clock

WASI's clocks stand still within a call and move one tick between calls. The engine
waits for time in places (Sys_Sleep in a loop until a millisecond passes), which would
never end, so time here is the host's plus what this call has slept, plus a little for
each reading; the next call starts from whichever is later.

===============================================================================
*/

namespace {

uint64_t clockNs = 1000000;		// what Sys_Milliseconds and the rest report

// one of the host's two clocks: WASI's, and in render the picture's; each starts anywhere
struct hostClock_t {
	uint64_t	base;
	bool		started;
};
hostClock_t callClock;
hostClock_t pictureClock;

void SetHostTime( hostClock_t& clock, uint64_t hostNs ) {
	if ( !clock.started ) {
		clock.started = true;
		clock.base = hostNs - clockNs;
	}
	// a map load can hold one call for minutes: to the engine that is a short frame, not a
	// server or a player that has been silent for as long
	if ( hostNs - clock.base > clockNs + 1000000000ull ) {
		clock.base = hostNs - clockNs - 33000000ull;
	}
	const uint64_t now = hostNs - clock.base;
	if ( now > clockNs ) {
		clockNs = now;
	}
}

void SampleHostTime( void ) {
	uint64_t ns = 0;
#if !defined( ID_DEDICATED )	// a server has no picture, and may not ask
	if ( vh_phase == VH_PHASE_RENDER ) {
		uint32_t refresh = 0;
		vh_render_time( &ns, &refresh );
		SetHostTime( pictureClock, ns );
		return;
	}
#endif
	if ( !pictureClock.started ) {	// a client's frames follow the picture's clock alone
		struct timespec ts;
		clock_gettime( CLOCK_MONOTONIC, &ts );
		ns = static_cast< uint64_t >( ts.tv_sec ) * 1000000000ull + ts.tv_nsec;
		SetHostTime( callClock, ns );
	}
}

uint64_t ReadClock( void ) {
	clockNs += 100;		// so that a loop waiting for time ends
	return clockNs;
}

bool quitRequested = false;
int quitCode = 0;
char quitReason[ 128 ];

void LeaveIfAsked( void ) {
	// exit is only allowed in init and update
	if ( quitRequested && vh_phase != VH_PHASE_RENDER ) {
		vh_exit( quitCode, quitReason );
	}
}

#if !defined( ID_DEDICATED )
void SampleFrameSize( void ) {
	uint32_t width = 0, height = 0;
	vh_display_size( &width, &height );
	VH_SetFrameSize( width, height );
}
#endif

bool renderTest = false;		// drawing vh_rendertest.cpp's scene instead of the game

// thrown to leave the engine's frame when it quits inside valhalla_render
struct vhQuit_t {};

/*
The command line: the defaults, then /assets/valhalla.txt if the player's data has one
(one line of "+set name value" and "+command" words, as on the desktop).
*/
std::vector< std::string > arguments;
vhMatch_t match;		// a session server's

void AddWords( const char* text ) {
	std::string word;
	bool quoted = false;
	bool open = false;
	for ( const char* c = text; ; c++ ) {
		if ( *c == '"' ) {
			quoted = !quoted;
			open = true;
			continue;
		}
		if ( *c == '\0' || ( !quoted && ( *c == ' ' || *c == '\t' || *c == '\r' || *c == '\n' ) ) ) {
			if ( open || !word.empty() ) {
				arguments.push_back( word );
			}
			word.clear();
			open = false;
			if ( *c == '\0' ) {
				break;
			}
			continue;
		}
		word += *c;
	}
}

void BuildCommandLine( void ) {
	AddWords( "+set fs_basepath " VH_ROOT_DATA " +set fs_cdpath " VH_ROOT_ENGINE " +set fs_savepath " VH_ROOT_SAVE );
	FILE* f = fopen( VH_ROOT_DATA "/valhalla.txt", "rb" );
	if ( f != NULL ) {
		char text[ 4096 ];
		const size_t length = fread( text, 1, sizeof( text ) - 1, f );
		text[ length ] = '\0';
		fclose( f );
		AddWords( text );
	}
	if ( VH_Session() != VH_SESSION_NONE ) {
		// the lobby picks the map; one for the ROM of one module would start a second match here
		for ( size_t i = 0; i < arguments.size(); ) {
			if ( idStr::Icmp( arguments[ i ].c_str(), "+spawnServer" ) != 0 ) {
				i++;
				continue;
			}
			do {
				arguments.erase( arguments.begin() + i );
			} while ( i < arguments.size() && arguments[ i ][ 0 ] != '+' );
		}
		// the other half may load for as long as Valhalla lets it, and says nothing meanwhile
		AddWords( "+set net_serverClientTimeout 360 +set net_clientServerTimeout 360" );
	}
	if ( VH_SessionMatch( match ) ) {
		for ( const auto& cvar : VH_MatchCvars( match ) ) {
			arguments.push_back( "+set" );
			arguments.push_back( cvar.first );
			arguments.push_back( cvar.second );
		}
		arguments.push_back( "+spawnServer" );
		arguments.push_back( VH_MatchMap( match ) );
		Sys_Printf( "match: %s, %s, %d players and bots, skill %s, %d minutes, team damage %d\n", VH_MatchMap( match ),
			VH_MatchValue( VH_MATCH_MODES, match.mode ), match.fill, VH_MatchValue( VH_MATCH_SKILLS, match.skill ),
			match.timeLimit, match.teamDamage ? 1 : 0 );
	}
}

// the host changed the settings while the match runs
void FollowMatchSettings( void ) {
	if ( !VH_SessionMatchChanged() ) {
		return;
	}
	const vhMatch_t before = match;
	VH_SessionMatch( match );
	for ( const auto& cvar : VH_MatchCvars( match ) ) {
		cvarSystem->SetCVarString( cvar.first.c_str(), cvar.second.c_str() );
	}
	if ( VH_MatchNeedsRestart( before, match ) ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "spawnServer %s\n", VH_MatchMap( match ) ) );
	}
}

// one entry point's share of the engine; anything the engine does not handle itself ends the ROM with a message
template< typename T > void Guarded( T work ) {
	const char* problem = NULL;
	char text[ 512 ];
	try {
		work();
	} catch ( const vhQuit_t& ) {
	} catch ( const idException& e ) {
		idStr::Copynz( text, e.error, sizeof( text ) );
		problem = text;
	} catch ( const std::exception& e ) {
		idStr::Copynz( text, e.what(), sizeof( text ) );
		problem = text;
	} catch ( ... ) {
		problem = "unknown exception";
	}
	if ( problem != NULL ) {
		try {
			Sys_Error( "Unhandled: %s", problem );
		} catch ( const vhQuit_t& ) {
		}
	}
}

#if !defined( ID_DEDICATED )
/*
The player's name is Valhalla's: a profile or a config may hold another one, so it is looked at
before every frame. The game's names are single bytes, so Latin letters lose their accents and
other scripts are left out; what the console or a colour code would read is left out too.
*/
void UsePlayerName( void ) {
	static bool asked = false;
	static char name[ VH_NAME_MAX + 1 ];
	if ( !asked ) {
		asked = true;
		char given[ VH_NAME_MAX + 1 ];
		vh_player_name( VH_SessionSeat(), given, sizeof( given ) );
		VH_PlainName( given, name, sizeof( name ) );
	}
	if ( name[ 0 ] != '\0' && idStr::Cmp( cvarSystem->GetCVarString( "ui_name" ), name ) != 0 ) {
		cvarSystem->SetCVarString( "ui_name", name );
	}
}

idCVar vh_camera( "vh_camera", "0 0 0 0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_PROFILE, "the camera settings last taken from Valhalla: mouse, stick, invert up and down, invert left and right" );

/*
The player's camera settings in Valhalla are where the game's start from: each is taken over when
it differs from the one taken last (vh_camera, kept with the game's own settings), so a change
made in the game's menus stays, and going back to "the game's own" in Valhalla undoes it. The
game's profile may load at any time, so they are looked at before every frame.
*/
void UseCameraSettings( void ) {
	static bool asked = false;
	static vh_prefs_t prefs;
	if ( !asked ) {
		asked = true;
		if ( vh_prefs( 0, &prefs, sizeof( prefs ) ) < 0 ) {
			memset( &prefs, 0, sizeof( prefs ) );
		}
		if ( prefs.fov != 0 ) {		// the game never saves this one
			cvarSystem->SetCVarString( "g_fov", va( "%d", idMath::Ftoi( VH_GameFov( prefs.fov ) + 0.5f ) ) );
		}
	}
	const char* now = va( "%d %d %d %d", prefs.mouse_look, prefs.stick_look, prefs.invert_y, prefs.invert_x );
	if ( idStr::Cmp( vh_camera.GetString(), now ) == 0 ) {
		return;
	}
	int mouse = 0, stick = 0, invertY = 0, invertX = 0;
	sscanf( vh_camera.GetString(), "%d %d %d %d", &mouse, &stick, &invertY, &invertX );
	vh_camera.SetString( now );
	if ( mouse != prefs.mouse_look ) {
		cvarSystem->SetCVarFloat( "sensitivity", prefs.mouse_look != 0 ? VH_MouseSensitivity( prefs.mouse_look ) : 5.0f );
	}
	if ( stick != prefs.stick_look ) {
		const float speed = prefs.stick_look != 0 ? VH_StickYawSpeed( prefs.stick_look ) : 200.0f;
		cvarSystem->SetCVarFloat( "in_aim_yawSpeed", speed );
		cvarSystem->SetCVarFloat( "in_aim_pitchSpeed", speed * 0.7f );	// the game's own proportion
	}
	if ( invertY != prefs.invert_y ) {
		cvarSystem->SetCVarFloat( "m_pitch", prefs.invert_y ? -VH_CAMERA_M_YAW : VH_CAMERA_M_YAW );
		cvarSystem->SetCVarBool( "in_aim_invertPitch", prefs.invert_y != 0 );
	}
	if ( invertX != prefs.invert_x ) {
		cvarSystem->SetCVarFloat( "m_yaw", prefs.invert_x ? -VH_CAMERA_M_YAW : VH_CAMERA_M_YAW );
		cvarSystem->SetCVarBool( "in_aim_invertYaw", prefs.invert_x != 0 );
	}
}

/*
In a session there is one server to play on and Valhalla has already brought everyone to it: the
player's half joins it by itself, and again after a map change or an error dropped it. Leaving
the match is leaving the game, through Valhalla.
*/
void JoinSession( void ) {
	static int nextTry = 0;
	if ( VH_Session() != VH_SESSION_IS_CLIENT || idAsyncNetwork::client.IsActive() || Sys_Milliseconds() < nextTry ) {
		return;
	}
	nextTry = Sys_Milliseconds() + 3000;
	idAsyncNetwork::client.ConnectToServer( VH_ServerAddress() );
}
#endif

idCmdArgs load;				// the command that loads a map
enum { LOAD_NONE, LOAD_COMING, LOAD_NOW } loadState = LOAD_NONE;

void RunFrame( void ) {
	Guarded( []() {
		if ( loadState == LOAD_COMING ) {
			loadState = LOAD_NOW;
			cmdSystem->BufferCommandArgs( CMD_EXEC_APPEND, load );
		}
#if !defined( ID_DEDICATED )
		UsePlayerName();
		UseCameraSettings();
		JoinSession();
#else
		FollowMatchSettings();
		if ( VH_Session() == VH_SESSION_IS_SERVER ) {
			idAsyncNetwork::server.DropAbsentClients( VH_ClientPresent );
		}
#endif
		common->Frame();
	} );
}

} // namespace

bool VH_LoadNextFrame( const idCmdArgs& args ) {
	if ( vh_phase != VH_PHASE_RENDER || loadState == LOAD_NOW ) {
		loadState = LOAD_NONE;
		return false;		// nobody sees a picture during start-up or on a server
	}
	load = args;
	loadState = LOAD_COMING;
	return true;
}

bool VH_JoiningMatch( void ) {
	return VH_Session() == VH_SESSION_IS_CLIENT && session != NULL && !session->MapSpawned();
}

bool VH_LoadComing( void ) {
	return loadState == LOAD_COMING;
}

/*
===============================================================================

	Session test

With the word "sessionTest" on the command line of both halves, no engine starts: the
player's half sends packets of many sizes through an idPort, the server's sends them back,
and what returns is compared (valhalla/test_session.sh).

===============================================================================
*/

namespace {

bool sessionTest = false;
idPort testPort;

const int TEST_SIZES[] = { 1, 17, 1012, 1013, 1400, 5000, 16384 };
const int TEST_ROUNDS = 4;

byte TestByte( int packet, int index ) {
	return static_cast< byte >( packet * 31 + index * 7 + ( index >> 8 ) );
}

void SessionTestFrame( void ) {
	static byte data[ 16384 ];
	static int sent = 0, returned = 0, wrong = 0;
	const int sizes = sizeof( TEST_SIZES ) / sizeof( TEST_SIZES[ 0 ] );
	const int total = sizes * TEST_ROUNDS;
	netadr_t from;
	int size;

	if ( VH_Session() == VH_SESSION_IS_SERVER ) {
		while ( testPort.GetPacket( from, data, size, sizeof( data ) ) ) {
			testPort.SendPacket( from, data, size );
			static bool told[ VH_SESSION_SEATS ];
			if ( !told[ from.ip[ 3 ] % VH_SESSION_SEATS ] ) {
				told[ from.ip[ 3 ] % VH_SESSION_SEATS ] = true;
				Sys_Printf( "session test: seat %d has rank %d\n", from.ip[ 3 ], VH_SessionRank( from.ip[ 3 ] ) );
			}
		}
		return;
	}
#if !defined( ID_DEDICATED )
	if ( sent == 0 ) {
		char name[ VH_NAME_MAX + 1 ];
		vh_player_name( VH_SessionSeat(), name, sizeof( name ) );
		Sys_Printf( "session test: seat %d is %s\n", VH_SessionSeat(), name );
	}
#endif
	while ( testPort.GetPacket( from, data, size, sizeof( data ) ) ) {
		bool same = Sys_CompareNetAdrBase( from, VH_ServerAddress() ) && size == TEST_SIZES[ returned % sizes ];
		for ( int i = 0; same && i < size; i++ ) {
			same = data[ i ] == TestByte( returned, i );
		}
		returned++;
		wrong += same ? 0 : 1;
		if ( returned == total ) {
			Sys_Printf( "session test: %d of %d packets returned, %d wrong\n", returned, total, wrong );
		}
	}
	if ( sent < total ) {
		size = TEST_SIZES[ sent % sizes ];
		for ( int i = 0; i < size; i++ ) {
			data[ i ] = TestByte( sent, i );
		}
		testPort.SendPacket( VH_ServerAddress(), data, size );
		sent++;
	}
}

bool StartSessionTest( void ) {
	for ( size_t i = 0; i < arguments.size(); i++ ) {
		sessionTest |= arguments[ i ] == "sessionTest";
	}
	if ( sessionTest ) {
		testPort.InitForPort( VH_Session() == VH_SESSION_IS_SERVER ? PORT_SERVER : PORT_ANY );
	}
	return sessionTest;
}

} // namespace

/*
===============================================================================

	What the entry points (vh_session.cpp) run

The dedicated server runs in VH_Update. The client runs its whole frame, game
tics included, in VH_Render: only there may a ROM draw, and the engine's own
timing decides which frames run a tic (com_unlockFPS), so nothing is lost at any
refresh rate. The ROM is not a rollback ROM, so render may change state.

===============================================================================
*/

void VH_Init( void ) {
	vh_phase = VH_PHASE_INIT;
	setlocale( LC_CTYPE, "C.UTF-8" );	// in "C" the wide printf functions stop at the first letter that is not ASCII
	SampleHostTime();
	BuildCommandLine();
	if ( StartSessionTest() ) {
		return;
	}
#if !defined( ID_DEDICATED )
	SampleFrameSize();
#endif
	static std::vector< const char* > argv;
	for ( size_t i = 0; i < arguments.size(); i++ ) {
		argv.push_back( arguments[ i ].c_str() );
	}
	Guarded( []() { common->Init( static_cast< int >( argv.size() ), argv.data(), NULL ); } );
	LeaveIfAsked();
}

void VH_Update( void ) {
	vh_phase = VH_PHASE_UPDATE;
	LeaveIfAsked();
	SampleHostTime();
	if ( sessionTest ) {
		SessionTestFrame();
		return;
	}
#if defined( ID_DEDICATED )
	RunFrame();
	LeaveIfAsked();
#else
	if ( !VH_JoiningMatch() ) {	// the main menu is behind the picture then: nobody should press its buttons
		VH_SampleInput();
	}
#endif
}

void VH_Render( void ) {
	vh_phase = VH_PHASE_RENDER;
	if ( quitRequested || sessionTest ) {
		return;
	}
#if !defined( ID_DEDICATED )
	SampleHostTime();
	SampleFrameSize();
	if ( renderTest ) {
		static bool shown = false;
		if ( !shown ) {
			shown = true;
			Guarded( []() {
				UsePlayerName();
				UseCameraSettings();
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "gamepadRumble 1 1 100" );
				common->Printf( "name test: %s\n", cvarSystem->GetCVarString( "ui_name" ) );
			} );
		}
		Guarded( VH_RenderTestFrame );
		return;
	}
	RunFrame();
	MegaTexture_RunWorkers( 6 );	// the terrain's tiles, about a millisecond each
	VH_SoundFrame();
#endif
}

/*
===============================================================================

	Quitting and errors

===============================================================================
*/

static void VH_Quit( int code, const char* reason ) {
	quitRequested = true;
	quitCode = code;
	idStr::Copynz( quitReason, reason, sizeof( quitReason ) );
	LeaveIfAsked();
	throw vhQuit_t();	// out of the engine's frame; the next update leaves
}

void Sys_Quit( void ) {
	VH_Quit( 0, "" );
}

void Sys_Relaunch( const std::vector< std::string >& ) {
	// a ROM can't start itself again; the player starts the game from the library
}

void Sys_Printf( const char* msg, ... ) {
	va_list argptr;
	if ( msg == NULL ) {
		return;
	}
	va_start( argptr, msg );
	Sys_VPrintf( msg, argptr );
	va_end( argptr );
}

void Sys_VPrintf( const char* msg, va_list arg ) {
	char text[ 4096 ];
	if ( msg == NULL ) {
		return;
	}
	idStr::vsnPrintf( text, sizeof( text ) - 1, msg, arg );
	text[ sizeof( text ) - 1 ] = '\0';
	fputs( text, stdout );
}

void Sys_DebugPrintf( const char* fmt, ... ) {
	va_list argptr;
	if ( fmt == NULL ) {
		return;
	}
	va_start( argptr, fmt );
	Sys_VPrintf( fmt, argptr );
	va_end( argptr );
}

void Sys_DebugVPrintf( const char* fmt, va_list arg ) {
	Sys_VPrintf( fmt, arg );
}

void Sys_Error( const char* error, ... ) {
	char text[ 4096 ];
	va_list argptr;
	va_start( argptr, error );
	idStr::vsnPrintf( text, sizeof( text ) - 1, error != NULL ? error : "unknown error", argptr );
	va_end( argptr );
	text[ sizeof( text ) - 1 ] = '\0';
	fprintf( stderr, "Sys_Error: %s\n", text );
	fflush( NULL );
#if !defined( ID_DEDICATED )
	if ( vh_phase == VH_PHASE_INIT && VH_RenderTestWanted() ) {
		renderTest = true;
		throw vhQuit_t();
	}
#endif
	VH_Quit( 1, text );
}

void Sys_SetFatalError( const char* error ) {
	if ( error != NULL && error[ 0 ] != '\0' ) {
		fprintf( stderr, "fatal error: %s\n", error );
	}
}

/*
===============================================================================

	Time

===============================================================================
*/

int Sys_Milliseconds( void ) {
	return static_cast< int >( ReadClock() / 1000000ull );
}

void Sys_Sleep( int msec ) {
	clockNs += static_cast< uint64_t >( Max( msec, 1 ) ) * 1000000ull;
}

time_t Sys_RealTime( sysTime_t* sysTime ) {
	const time_t now = time( NULL );	// Valhalla's recorded clock, always UTC
	if ( sysTime != NULL ) {
		struct tm t;
		gmtime_r( &now, &t );
		sysTime->tm_sec = t.tm_sec;
		sysTime->tm_min = t.tm_min;
		sysTime->tm_hour = t.tm_hour;
		sysTime->tm_mday = t.tm_mday;
		sysTime->tm_mon = t.tm_mon;
		sysTime->tm_year = t.tm_year;
		sysTime->tm_wday = t.tm_wday;
		sysTime->tm_yday = t.tm_yday;
		sysTime->tm_isdst = 0;
	}
	return now;
}

double Sys_GetClockTicks( void ) {
	return static_cast< double >( ReadClock() );
}

double Sys_GetClockTicksNoFlush( void ) {
	return Sys_GetClockTicks();
}

double Sys_ClockTicksPerSecond( void ) {
	return 1000000000.0;
}

/*
===============================================================================

	System information

===============================================================================
*/

void Sys_CPUInfo( cpuInfo_t& info ) {
	info.logicalNum = 1;
	info.physicalNum = 1;
	info.hyperThreadedStatus = HT_DISABLED;
}

cpuid_t Sys_GetProcessorId( void ) {
	return static_cast< cpuid_t >( 0 );
}

const char* Sys_GetProcessorString( void ) {
	return "Valhalla (WebAssembly)";
}

const char* Sys_FPU_GetState( void ) {
	return "OK";
}

bool Sys_FPU_StackIsEmpty( void ) {
	return true;
}

void Sys_FPU_SetFTZ( bool ) {
}

void Sys_FPU_SetDAZ( bool ) {
}

void Sys_FPU_EnableExceptions( int ) {
}

const char* Sys_GetEnv( const char* name ) {
	return name != NULL ? getenv( name ) : NULL;
}

void Sys_GetCurrentMemoryStatus( sysMemoryStats_t& stats ) {
	memset( &stats, 0, sizeof( stats ) );
	stats.totalPhysical = 4096;		// a ROM's address space; the manifest caps it lower
	stats.availPhysical = stats.totalPhysical - static_cast< int >( __builtin_wasm_memory_size( 0 ) / 16 );
}

void Sys_GetExeLaunchMemoryStatus( sysMemoryStats_t& stats ) {
	Sys_GetCurrentMemoryStatus( stats );
}

void Sys_GetProcessMemoryStatus( sysProcessMemoryStats_t& stats ) {
	memset( &stats, 0, sizeof( stats ) );
	Sys_GetCurrentMemoryStatus( stats.globalStats );
}

/*
===============================================================================

	Threads

There are none (docs: idLib's SysThread_wasi.cpp); the critical sections and events of
the engine's own thread layer have nobody to guard against.

===============================================================================
*/

xthreadInfo* g_threads[ 16 ];
int g_thread_count = 0;

void Sys_CreateThread( xthread_t, void*, threadPriority_e, xthreadInfo& info, const char* name, xthreadInfo*[], int* ) {
	info.threadHandle = 0;
	info.threadId = 0;
	info.name = name;
}

void Sys_DestroyThread( xthreadInfo& info ) {
	info.threadHandle = 0;
}

void Sys_RequestThreadStop( xthreadInfo& ) {
}

bool Sys_IsThreadStopRequested( const xthreadInfo& ) {
	return true;
}

bool Sys_IsCurrentThreadStopRequested( void ) {
	return false;
}

const char* Sys_GetThreadName( int* index ) {
	if ( index != NULL ) {
		*index = -1;
	}
	return "main";
}

void Sys_EnterCriticalSection( int ) {
}

void Sys_LeaveCriticalSection( int ) {
}

void Sys_WaitForEvent( int ) {
}

void Sys_TriggerEvent( int ) {
}

/*
===============================================================================

	Everything else

===============================================================================
*/

void Sys_Init( void ) {
}

void Sys_Shutdown( void ) {
}

void Sys_InitInput( void ) {
}

void Sys_ShutdownInput( void ) {
}

void Sys_PumpEvents( void ) {
	Sys_GenerateEvents();
}

void Sys_GenerateEvents( void ) {
#if !defined( ID_DEDICATED )
	void Sys_ProcessSDLEvents( void );	// sys/sdl/sdl_events.cpp
	Sys_ProcessSDLEvents();
#endif
}

void Sys_ShowWindow( bool ) {
}

bool Sys_IsWindowVisible( void ) {
	return true;
}

void Sys_ShowConsole( int, bool ) {
}

void Sys_ShowSplashScreen( bool ) {
}

void Sys_SetConsoleName( const char* ) {
}

wchar_t* Sys_GetClipboardData( void ) {
	return NULL;
}

int Sys_MessageBox( const char* title, const char* buffer, messageBoxType_t ) {
	Sys_Printf( "%s: %s\n", title, buffer );
	return 0;
}

sdLogitechLCDSystem* Sys_GetLogitechLCDSystem( void ) {
	return NULL;
}

void Posix_ShutdownConsole( void ) {
}

bool Sys_StdinIsPipe( void ) {
	return false;
}
