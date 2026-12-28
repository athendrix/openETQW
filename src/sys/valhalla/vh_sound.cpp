// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sound: the engine's mixer (44.1 kHz, whole blocks, timed by the clock) into Valhalla's
// 48 kHz stream (vh_public.h). There is no sound thread; VH_SoundFrame runs the mixer once
// a frame, as posix_soundthread.cpp does once a tick.

#include "../../framework/precompiled.h"
#pragma hdrstop

#include <vector>

#include <valhalla.h>

#include "../../sound/AudioHardware.h"
#include "../../sound/SoundSystem.h"
#include "vh_public.h"

namespace {

const int MIX_RATE = 44100;
const int MIX_CHANNELS = 2;

std::vector< int16_t > pending;		// 48 kHz stereo the host has not taken yet

class idAudioHardwareValhalla : public idAudioHardware {
public:
	idAudioHardwareValhalla() : position( 0 ) {
		memset( mixBuffer, 0, sizeof( mixBuffer ) );
		memset( last, 0, sizeof( last ) );
	}

	virtual bool Initialize() override {
		pending.clear();
		common->Printf( "Valhalla audio: %d Hz mixed, %d Hz out\n", MIX_RATE, VH_AUDIO_RATE );
		return true;
	}
	virtual bool Lock( void**, ulong* ) override { return false; }
	virtual bool Unlock( void*, dword ) override { return false; }
	virtual bool GetCurrentPosition( ulong* ) override { return false; }
	virtual bool Flush() override { return true; }

	// linear resampling, carrying the position and the last frame from block to block
	virtual void Write( bool ) override {
		if ( pending.size() > VH_AUDIO_RATE * MIX_CHANNELS / 2 ) {
			return;		// the host takes nothing (a muted or paused launcher)
		}
		// position is in 1/VH_AUDIO_RATE input frames, from the last frame of the previous block
		const int64_t end = static_cast< int64_t >( MIXBUFFER_SAMPLES ) * VH_AUDIO_RATE;
		for ( ; position < end; position += MIX_RATE ) {
			const int index = static_cast< int >( position / VH_AUDIO_RATE );
			const int fraction = static_cast< int >( position % VH_AUDIO_RATE );
			const short* a = index == 0 ? last : &mixBuffer[ ( index - 1 ) * MIX_CHANNELS ];
			const short* b = &mixBuffer[ index * MIX_CHANNELS ];
			for ( int c = 0; c < MIX_CHANNELS; c++ ) {
				pending.push_back( static_cast< int16_t >( a[ c ] + static_cast< int64_t >( b[ c ] - a[ c ] ) * fraction / VH_AUDIO_RATE ) );
			}
		}
		position -= end;
		memcpy( last, &mixBuffer[ ( MIXBUFFER_SAMPLES - 1 ) * MIX_CHANNELS ], sizeof( last ) );
	}

	virtual int GetNumberOfSpeakers() override { return MIX_CHANNELS; }
	virtual int GetMixBufferSize() override { return sizeof( mixBuffer ); }
	virtual short* GetMixBuffer() override { return mixBuffer; }

private:
	short	mixBuffer[ MIXBUFFER_SAMPLES * MIX_CHANNELS ];
	short	last[ MIX_CHANNELS ];
	int64_t	position;
};

} // namespace

void VH_SoundFrame( void ) {
	if ( common == NULL || !common->IsInitialized() || soundSystem == NULL ) {
		return;
	}
	soundSystem->AsyncUpdate( Sys_Milliseconds() );
	if ( !pending.empty() ) {
		const int32_t frames = vh_audio_stream( 0, pending.data(), pending.size() / MIX_CHANNELS );
		if ( frames > 0 ) {
			pending.erase( pending.begin(), pending.begin() + frames * MIX_CHANNELS );
		}
	}
}

idAudioHardware* idAudioHardware::Alloc() {
	return new idAudioHardwareValhalla();
}

idAudioHardware::~idAudioHardware() {
}

// the options menu's devices: the player picks one in Valhalla, not here
void Sys_ListAudioPlaybackDevices( idWStrList& names ) {
	names.Clear();
}
