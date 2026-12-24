// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef __VH_NAME_H__
#define __VH_NAME_H__

#include <stddef.h>

/*
Writes a UTF-8 name as plain ASCII: accents are taken off the Latin letters, and what the
game can't show or would read as something else ('^' colours, '"', ';', '%', '\') is left out.
*/
inline void VH_PlainName( const char* name, char* out, size_t size ) {
	// U+00C0 to U+00FF
	static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOO*OUUUUYTsaaaaaaaceeeeiiiidnooooo*ouuuuyty";
	size_t length = 0;
	const unsigned char* c = reinterpret_cast< const unsigned char* >( name );
	while ( *c != 0 && length + 1 < size ) {
		char letter = 0;
		if ( *c < 0x80 ) {
			letter = static_cast< char >( *c++ );
			if ( letter < ' ' || letter == 0x7f || letter == '^' || letter == '"' || letter == ';' || letter == '%' || letter == '\\' ) {
				continue;
			}
		} else {
			if ( *c == 0xC3 && ( c[ 1 ] & 0xC0 ) == 0x80 && latin1[ c[ 1 ] - 0x80 ] != '*' ) {
				letter = latin1[ c[ 1 ] - 0x80 ];
			}
			for ( c++; ( *c & 0xC0 ) == 0x80; c++ ) {
			}
			if ( letter == 0 ) {
				continue;
			}
		}
		if ( letter == ' ' && ( length == 0 || out[ length - 1 ] == ' ' ) ) {
			continue;
		}
		out[ length++ ] = letter;
	}
	while ( length > 0 && out[ length - 1 ] == ' ' ) {
		length--;
	}
	out[ length ] = '\0';
}

#endif /* !__VH_NAME_H__ */
