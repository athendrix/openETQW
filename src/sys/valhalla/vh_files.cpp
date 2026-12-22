// SPDX-License-Identifier: GPL-3.0-or-later
//
// Folders, file lists and the game module of a Valhalla ROM (vh_public.h).

#include "../../framework/precompiled.h"
#pragma hdrstop

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sys_local.h"
#include "vh_public.h"

const char* Sys_EXEPath( void ) {
	return VH_ROOT_ENGINE "/openETQW";
}

const char* Sys_DefaultBasePath( void ) {
	return VH_ROOT_DATA;
}

const char* Sys_DefaultCDPath( void ) {
	return VH_ROOT_ENGINE;
}

const char* Sys_DefaultSavePath( void ) {
	return VH_ROOT_SAVE;
}

const char* Sys_DefaultUserPath( void ) {
	return VH_ROOT_SAVE;
}

// the data is bound to the ROM: there is nothing to look for and nobody to ask
void Sys_AppendRetailDataCandidates( idStrList&, idStrList& ) {
}

bool Sys_PromptForRetailData( idStr&, const char* ) {
	return false;
}

void Sys_Mkdir( const char* path ) {
	if ( path != NULL && path[ 0 ] != '\0' ) {
		mkdir( path, 0755 );
	}
}

int Sys_Rmdir( const char* path ) {
	return path != NULL && path[ 0 ] != '\0' ? rmdir( path ) : -1;
}

long Sys_FileTimeStamp( FILE* f ) {
	struct stat st;
	return f != NULL && fstat( fileno( f ), &st ) == 0 ? static_cast< long >( st.st_mtime ) : -1;
}

int Sys_ListFiles( const char* directory, const char* extension, idList< idStr >& list ) {
	list.Clear();
	if ( directory == NULL || directory[ 0 ] == '\0' ) {
		return 0;
	}
	DIR* dir = opendir( directory );
	if ( dir == NULL ) {
		return -1;
	}
	while ( struct dirent* entry = readdir( dir ) ) {
		if ( entry->d_name[ 0 ] == '.' ) {
			continue;
		}
		if ( extension != NULL && extension[ 0 ] != '\0' ) {
			const char* ext = strrchr( entry->d_name, '.' );
			if ( ext == NULL || idStr::Icmp( ext, extension ) != 0 ) {
				continue;
			}
		}
		list.Append( idStr( entry->d_name ) );
	}
	closedir( dir );
	return list.Num();
}

// WASI has no temporary files (wasi-libc leaves tmpfile out): a few scratch names, reused
extern "C" FILE* tmpfile( void ) {
	static int next = 0;
	char name[ 64 ];
	mkdir( VH_ROOT_SAVE, 0755 );
	idStr::snPrintf( name, sizeof( name ), VH_ROOT_SAVE "/scratch%d.tmp", next++ & 7 );
	return fopen( name, "w+b" );
}

/*
===============================================================================

	The game module

On the desktop the game is a dynamic library with its own copy of idLib. Here it is
linked in, still with its own copy: valhalla/isolate_game.py renames every symbol the
game defines except this one, so the two copies can't meet.

===============================================================================
*/

extern "C" gameExport_t* GetGameAPI( gameImport_t* import );

static int staticGameModule;	// its address is the "library handle"

bool Sys_GetGameModuleRootDirectory( char* moduleRoot, int moduleRootSize ) {
	if ( moduleRoot != NULL && moduleRootSize > 0 ) {
		moduleRoot[ 0 ] = '\0';
	}
	return false;
}

void* Sys_DLL_Load( const char* dllName, bool ) {
	return dllName != NULL && strstr( dllName, "game" ) != NULL ? &staticGameModule : NULL;
}

void* Sys_DLL_GetProcAddress( void* dllHandle, const char* procName ) {
	if ( dllHandle == &staticGameModule && procName != NULL && strcmp( procName, "GetGameAPI" ) == 0 ) {
		return reinterpret_cast< void* >( GetGameAPI );
	}
	return NULL;
}

void Sys_DLL_Unload( void* ) {
}
