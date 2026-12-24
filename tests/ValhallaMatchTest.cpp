// SPDX-License-Identifier: GPL-3.0-or-later
/*
===========================================================================
openETQW Asset-Free Test Harness: ValhallaMatchTest.cpp
A lobby's settings as the match's cvars: the choices in the ROM's manifest (its path is the
argument) are the ones vh_match.h knows, in the same order. Also Valhalla's camera units, and
which of several gamepad vibrations plays.
===========================================================================
*/

#include "GamepadRumble.h"
#include "vh_camera.h"
#include "vh_match.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

static int failures = 0;

static void Check( bool ok, const char* what ) {
	if ( !ok ) {
		std::printf( "FAIL: %s\n", what );
		failures++;
	}
}

// the manifest's [[session.settings]] block of that name
static std::string Setting( const std::string& manifest, const char* name ) {
	const size_t start = manifest.find( std::string( "name = \"" ) + name + "\"" );
	return start == std::string::npos ? "" : manifest.substr( start, manifest.find( "[[", start ) - start );
}

template< int count > static void Choices( const std::string& manifest, const char* name, const vhChoice_t ( &choices )[ count ], int byDefault ) {
	std::string list = "choices = [";
	for ( int i = 0; i < count; i++ ) {
		list += std::string( i > 0 ? ", " : "" ) + "\"" + choices[ i ].shown + "\"";
	}
	const std::string setting = Setting( manifest, name );
	Check( setting.find( list + "]\n" ) != std::string::npos, name );
	Check( setting.find( std::string( "default = \"" ) + choices[ byDefault ].shown + "\"" ) != std::string::npos, "default choice" );
}

static std::string Value( const vhMatch_t& match, const char* name ) {
	for ( const auto& cvar : VH_MatchCvars( match ) ) {
		if ( cvar.first == name ) {
			return cvar.second;
		}
	}
	return "missing";
}

int main( int argc, char** argv ) {
	std::ifstream file( argc > 1 ? argv[ 1 ] : "" );
	std::stringstream text;
	text << file.rdbuf();
	const vhMatch_t match;
	Choices( text.str(), "map", VH_MATCH_MAPS, match.map );
	Choices( text.str(), "mode", VH_MATCH_MODES, match.mode );
	Choices( text.str(), "bot_skill", VH_MATCH_SKILLS, match.skill );

	Check( Value( match, "si_rules" ) == "sdGameRulesObjective" && Value( match, "bot_minClients" ) == "8", "defaults" );
	vhMatch_t people = match;
	people.fill = 0;
	Check( Value( people, "bot_enable" ) == "0" && Value( people, "bot_minClients" ) == "-1", "no bots" );
	Check( !VH_MatchNeedsRestart( match, people ), "bots can change in a match" );
	vhMatch_t other = match;
	other.map = 99;
	Check( std::string( VH_MatchMap( other ) ) == "area22", "an unknown map is the first" );
	Check( VH_MatchNeedsRestart( match, other ), "another map starts anew" );

	Check( std::fabs( VH_MouseSensitivity( 100 ) * VH_CAMERA_M_YAW - 0.05f ) < 1e-5f, "mouse speed" );
	Check( std::fabs( VH_StickYawSpeed( 100 ) - 180.0f ) < 1e-3f && VH_StickYawSpeed( 1000 ) == 1000.0f, "stick speed" );
	Check( std::fabs( VH_GameFov( 106 ) - 89.7f ) < 0.2f, "field of view" );

	sdGamepadRumble rumble;
	unsigned short low = 0, high = 0;
	Check( rumble.Play( 0, 1.0f, 1.0f, 300, 1.0f, low, high ) && low == 65535 && high == 65535, "full strength" );
	Check( !rumble.Play( 100, 0.2f, 0.2f, 100, 1.0f, low, high ), "a shot waits for an explosion" );
	Check( rumble.Play( 300, 0.2f, 0.2f, 100, 1.0f, low, high ), "and plays after it" );
	Check( rumble.Play( 310, 0.5f, 0.5f, 100, 1.0f, low, high ), "a stronger one replaces it" );
	Check( !rumble.Play( 900, 1.0f, 1.0f, 100, 0.0f, low, high ), "off" );
	Check( !rumble.Play( 900, std::nanf( "" ), -1.0f, 100, 1.0f, low, high ), "nonsense" );

	std::printf( "ValhallaMatchTest: %s\n", failures == 0 ? "PASS" : "FAIL" );
	return failures == 0 ? 0 : 1;
}
