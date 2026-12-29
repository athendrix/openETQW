// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef __VH_MATCH_H__
#define __VH_MATCH_H__

#include <string>
#include <utility>
#include <vector>

/*
The match a lobby's host sets up: the [[session.settings]] of valhalla/rom-session/manifest.toml
as the engine's cvars and map. An enum setting is the position of its choice, so the lists here
are in the manifest's order (tests/ValhallaMatchTest.cpp compares them).
*/

struct vhChoice_t {
	const char*	shown;		// in the lobby
	const char*	value;		// to the engine
};

static const vhChoice_t VH_MATCH_MAPS[] = {
	{ "Area 22", "area22" }, { "The Ark", "ark" }, { "Canyon", "canyon" }, { "Island", "island" },
	{ "Outskirts", "outskirts" }, { "Quarry", "quarry" }, { "Refinery", "refinery" }, { "Salvage", "salvage" },
	{ "Sewer", "sewer" }, { "Slipgate", "slipgate" }, { "Valley", "valley" }, { "Volcano", "volcano" }
};
static const vhChoice_t VH_MATCH_MODES[] = {
	{ "Objective", "sdGameRulesObjective" }, { "Stopwatch", "sdGameRulesStopWatch" }
};
static const vhChoice_t VH_MATCH_SKILLS[] = {
	{ "Easy", "0" }, { "Normal", "1" }, { "Expert", "2" }
};

struct vhMatch_t {
	int		map = 10;			// VH_MATCH_MAPS
	int		mode = 0;			// VH_MATCH_MODES
	int		fill = 8;			// bots join until this many play; 0 for no bots
	int		skill = 1;			// VH_MATCH_SKILLS
	int		timeLimit = 20;		// minutes
	bool	teamDamage = true;
};

template< int count > const char* VH_MatchValue( const vhChoice_t ( &choices )[ count ], int index ) {
	return choices[ index >= 0 && index < count ? index : 0 ].value;
}

inline const char* VH_MatchMap( const vhMatch_t& match ) {
	return VH_MatchValue( VH_MATCH_MAPS, match.map );
}

typedef std::vector< std::pair< std::string, std::string > > vhCvars_t;

inline vhCvars_t VH_MatchCvars( const vhMatch_t& match ) {
	vhCvars_t cvars;
	cvars.push_back( { "si_rules", VH_MatchValue( VH_MATCH_MODES, match.mode ) } );
	cvars.push_back( { "si_timelimit", std::to_string( match.timeLimit ) } );
	cvars.push_back( { "si_teamDamage", match.teamDamage ? "1" : "0" } );
	cvars.push_back( { "bot_enable", match.fill > 0 ? "1" : "0" } );
	cvars.push_back( { "bot_minClients", std::to_string( match.fill > 0 ? match.fill : -1 ) } );
	cvars.push_back( { "bot_skill", VH_MatchValue( VH_MATCH_SKILLS, match.skill ) } );
	// everyone came through the lobby, so the match starts with the first of them, and
	// they all run this very ROM, so there are no files to compare
	cvars.push_back( { "si_minPlayers", "1" } );
	cvars.push_back( { "si_readyPercent", "0" } );
	cvars.push_back( { "si_pure", "0" } );
	// removing people is Valhalla's: a kicked player's client would only join again
	cvars.push_back( { "g_complaintLimit", "0" } );
	cvars.push_back( { "g_complaintGUIDLimit", "0" } );
	cvars.push_back( { "g_maxPlayerWarnings", "0" } );
	cvars.push_back( { "si_needPass", "0" } );
	return cvars;
}

// another map or mode needs a new start; the rest takes effect in the running match
inline bool VH_MatchNeedsRestart( const vhMatch_t& before, const vhMatch_t& after ) {
	return before.map != after.map || before.mode != after.mode;
}

#endif /* !__VH_MATCH_H__ */
