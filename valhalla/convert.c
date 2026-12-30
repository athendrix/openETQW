// SPDX-License-Identifier: GPL-3.0-or-later
//
// The converter in "openetqw-installer.rune" (pack.sh --converter): turns a folder with
// Enemy Territory: QUAKE Wars into a game that runs in Valhalla. It runs in Valhalla's
// sandbox and sees four folders: /in is what the player picked, /self this rune, and what it
// writes to /out becomes the game. /self/rom is the engine, ready but for the game's files,
// which go to /out/assets in lower case, where the engine looks for them.

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PATH_SIZE = 1024, SEARCH_DEPTH = 3, MAX_DEPTH = 24 };

static char buffer[ 1 << 20 ];
static unsigned long long copied = 0;

static void Fail( const char* format, ... ) {
	va_list args;
	va_start( args, format );
	vfprintf( stderr, format, args );
	va_end( args );
	fputc( '\n', stderr );
	exit( 1 );
}

static void Join( char out[ PATH_SIZE ], const char* folder, const char* name ) {
	if ( snprintf( out, PATH_SIZE, "%s/%s", folder, name ) >= PATH_SIZE ) {
		Fail( "The path of %s is too long.", name );
	}
}

static int IsDots( const char* name ) {
	return strcmp( name, "." ) == 0 || strcmp( name, ".." ) == 0;
}

static int HasExtension( const char* name, const char* extension ) {
	const size_t length = strlen( name ), end = strlen( extension );
	return length > end && strcasecmp( name + length - end, extension ) == 0;
}

static int IsFolder( const char* path ) {
	struct stat info;
	return stat( path, &info ) == 0 && S_ISDIR( info.st_mode );
}

static void MakeFolder( const char* path ) {
	if ( mkdir( path, 0777 ) != 0 && errno != EEXIST ) {
		Fail( "Cannot make the folder %s: %s", path, strerror( errno ) );
	}
}

static void CopyFile( const char* from, const char* to ) {
	const int in = open( from, O_RDONLY );
	if ( in < 0 ) {
		Fail( "Cannot read %s: %s", from, strerror( errno ) );
	}
	// EXCL: two names that differ only in upper and lower case must not replace each other
	const int out = open( to, O_WRONLY | O_CREAT | O_EXCL, 0666 );
	if ( out < 0 ) {
		Fail( "Cannot write %s: %s", to, strerror( errno ) );
	}
	ssize_t size;
	while ( ( size = read( in, buffer, sizeof( buffer ) ) ) > 0 ) {
		for ( ssize_t at = 0; at < size; ) {
			const ssize_t wrote = write( out, buffer + at, size - at );
			if ( wrote <= 0 ) {
				Fail( "Cannot write %s: %s", to, strerror( errno ) );
			}
			at += wrote;
		}
		copied += size;
	}
	if ( size < 0 ) {
		Fail( "Cannot read %s: %s", from, strerror( errno ) );
	}
	close( in );
	if ( close( out ) != 0 ) {
		Fail( "Cannot write %s: %s", to, strerror( errno ) );
	}
}

// native programs, which Valhalla cannot run
static int IsProgram( const char* name ) {
	return HasExtension( name, ".exe" ) || HasExtension( name, ".dll" ) || HasExtension( name, ".so" );
}

static void CopyFolder( const char* from, const char* to, int isGame, int depth ) {
	if ( depth > MAX_DEPTH ) {
		Fail( "%s has too many folders inside each other.", from );
	}
	DIR* folder = opendir( from );
	if ( folder == NULL ) {
		Fail( "Cannot read the folder %s: %s", from, strerror( errno ) );
	}
	MakeFolder( to );
	const struct dirent* entry;
	while ( ( entry = readdir( folder ) ) != NULL ) {
		if ( IsDots( entry->d_name ) || ( isGame && IsProgram( entry->d_name ) ) ) {
			continue;
		}
		char source[ PATH_SIZE ], target[ PATH_SIZE ], name[ PATH_SIZE ];
		Join( source, from, entry->d_name );
		snprintf( name, sizeof( name ), "%s", entry->d_name );
		for ( char* c = name; isGame && *c != '\0'; c++ ) {
			*c = (char)tolower( (unsigned char)*c );
		}
		Join( target, to, name );
		if ( IsFolder( source ) ) {
			CopyFolder( source, target, isGame, depth + 1 );
			continue;
		}
		if ( isGame && HasExtension( name, ".pk4" ) ) {
			printf( "Adding %s\n", name );
			fflush( stdout );
		}
		CopyFile( source, target );
	}
	closedir( folder );
}

// the game's own first pack, not just any .pk4: a mod's folder has those too
static int IsGameBase( const char* path ) {
	DIR* folder = opendir( path );
	if ( folder == NULL ) {
		return 0;
	}
	int found = 0;
	const struct dirent* entry;
	while ( !found && ( entry = readdir( folder ) ) != NULL ) {
		found = strcasecmp( entry->d_name, "pak000.pk4" ) == 0;
	}
	closedir( folder );
	return found;
}

// The folder with the packs, in "path" or a few folders down: the player may have picked the
// game's folder, "base" itself, or one that holds the game's folder.
static int FindBase( char base[ PATH_SIZE ], const char* path, int depth ) {
	if ( IsGameBase( path ) ) {
		snprintf( base, PATH_SIZE, "%s", path );
		return 1;
	}
	if ( depth == SEARCH_DEPTH ) {
		return 0;
	}
	DIR* folder = opendir( path );
	if ( folder == NULL ) {
		return 0;
	}
	int found = 0;
	const struct dirent* entry;
	while ( !found && ( entry = readdir( folder ) ) != NULL ) {
		char inner[ PATH_SIZE ];
		if ( IsDots( entry->d_name ) ) {
			continue;
		}
		Join( inner, path, entry->d_name );
		found = IsFolder( inner ) && FindBase( base, inner, depth + 1 );
	}
	closedir( folder );
	return found;
}

int main( void ) {
	char base[ PATH_SIZE ], options[ PATH_SIZE ];
	if ( !FindBase( base, "/in", 0 ) ) {
		Fail( "This is not the Enemy Territory: QUAKE Wars folder: there is no pak000.pk4 in it. "
			"Pick the folder the game is installed in, the one with the folder \"base\"." );
	}

	CopyFolder( "/self/rom", "/out", 0, 0 );
	MakeFolder( "/out/assets" );
	CopyFolder( base, "/out/assets/base", 1, 0 );

	// engine options, if there are any, are beside "base"
	char* slash = strrchr( base, '/' );
	if ( slash != base ) {
		*slash = '\0';
		Join( options, base, "valhalla.txt" );
		if ( access( options, F_OK ) == 0 ) {
			CopyFile( options, "/out/assets/valhalla.txt" );
			printf( "Using the engine options in valhalla.txt\n" );
		}
	}
	printf( "Copied %llu MB. Valhalla now writes the game.\n", copied >> 20 );
	return 0;
}
