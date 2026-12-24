// SPDX-License-Identifier: GPL-3.0-or-later
/*
===========================================================================
openETQW Asset-Free Test Harness: ValhallaTextTest.cpp
Text in a Valhalla ROM. Its C library refuses "%hs", which emptied every row of the
menus' map and server lists; Printf_StripShortStrings (idlib) takes the 'h' out. The
player's name comes from Valhalla in UTF-8; VH_PlainName makes it one the game can show.
===========================================================================
*/

#include "text/PrintfFormat.h"
#include "vh_name.h"

#include <cstdio>
#include <cstring>
#include <cwchar>

static int failures = 0;

static void Format( const wchar_t* format, const wchar_t* wanted ) {
	wchar_t buffer[ 64 ];
	if ( std::wcscmp( Printf_StripShortStrings( format, buffer, 64 ), wanted ) != 0 ) {
		std::printf( "FAIL: format %ls became %ls\n", format, Printf_StripShortStrings( format, buffer, 64 ) );
		failures++;
	}
}

static void Name( const char* name, const char* wanted ) {
	char buffer[ 33 ];
	VH_PlainName( name, buffer, sizeof( buffer ) );
	if ( std::strcmp( buffer, wanted ) != 0 ) {
		std::printf( "FAIL: name '%s' became '%s'\n", name, buffer );
		failures++;
	}
}

int main() {
	Format( L"%hs\t%hs\t%hs", L"%s\t%s\t%s" );
	Format( L"%-10.3hs %*hs %hc", L"%-10.3s %*s %c" );
	Format( L"%hd %hu %ls %i", L"%hd %hu %ls %i" );
	Format( L"100%%hs %hs", L"100%%hs %s" );
	Format( L"%", L"%" );
	Format( L"%h", L"%h" );
	Format( L"%hs%", L"%s%" );
	Format( L"", L"" );

	// what does not fit is left as it is
	const char* format = "%hs and more";
	char small[ 6 ];
	if ( Printf_StripShortStrings( format, small, sizeof( small ) ) != format ) {
		std::printf( "FAIL: a format that does not fit was cut\n" );
		failures++;
	}

	Name( "Player One", "Player One" );
	Name( "Zo\xC3\xAB \xC3\x85ngstr\xC3\xB6m", "Zoe Angstrom" );
	Name( "\xC3\x97\xE3\x81\x82\xF0\x9F\x98\x80", "" );
	Name( "  a \xE3\x81\x82 b  ", "a b" );
	Name( "^1red\"; quit %s\\\n", "1red quit s" );
	Name( "cut\xC3", "cut" );
	Name( "0123456789012345678901234567890123456789", "01234567890123456789012345678901" );

	if ( failures == 0 ) {
		std::printf( "valhalla text: ok\n" );
	}
	return failures == 0 ? 0 : 1;
}
