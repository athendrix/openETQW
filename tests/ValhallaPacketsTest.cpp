// SPDX-License-Identifier: GPL-3.0-or-later
/*
===========================================================================
openETQW Asset-Free Test Harness: ValhallaPacketsTest.cpp
The engine's packets inside a Valhalla session's messages (src/sys/valhalla/vh_packets.h):
cutting and joining, repeated and lost messages, a full queue, and messages made to do harm.
===========================================================================
*/

#include "vh_packets.h"

#include <cstdio>
#include <random>

static int failures = 0;

static void Expect( bool ok, const char* what ) {
	if ( !ok ) {
		std::printf( "FAIL: %s\n", what );
		failures++;
	}
}

static std::vector< uint8_t > Bytes( size_t size, int seed ) {
	std::vector< uint8_t > data( size );
	for ( size_t i = 0; i < size; i++ ) {
		data[ i ] = static_cast< uint8_t >( seed * 31 + i * 7 + ( i >> 8 ) );
	}
	return data;
}

int main() {
	uint8_t message[ VH_MESSAGE_SIZE ];
	vhPacket_t packet;
	const size_t sizes[] = { 1, 2, 500, 1011, 1012, 1013, 1024, 1400, 5000, VH_PACKET_SIZE };

	// every size, each message arriving twice, past the wrap of the 16-bit numbers
	{
		vhPacketSender sender;
		vhPacketReceiver receiver;
		bool same = true;
		for ( int i = 0; i < 70000; i++ ) {
			const std::vector< uint8_t > data = Bytes( i % 997 == 0 ? sizes[ ( i / 997 ) % 10 ] : 40, i );
			same = same && sender.Push( static_cast< uint16_t >( i ), data.data(), data.size() );
			while ( size_t size = sender.Message( message ) ) {
				same = same && receiver.Message( message, size ) && receiver.Message( message, size );
			}
			same = same && receiver.Pop( packet ) && packet.data == data && packet.port == static_cast< uint16_t >( i );
			same = same && !receiver.Pop( packet );
		}
		Expect( same, "packets arrive once, whole and in order" );
	}

	// small packets share a message
	{
		vhPacketSender sender;
		vhPacketReceiver receiver;
		for ( int i = 0; i < 10; i++ ) {
			sender.Push( 1, Bytes( 50, i ).data(), 50 );
		}
		receiver.Message( message, sender.Message( message ) );
		int count = 0;
		while ( receiver.Pop( packet ) ) {
			Expect( packet.data == Bytes( 50, count ), "shared message" );
			count++;
		}
		Expect( count == 10 && sender.Message( message ) == 0, "ten small packets fit one message" );
	}

	// a message that was not taken comes again, unchanged
	{
		vhPacketSender sender;
		uint8_t again[ VH_MESSAGE_SIZE ];
		sender.Push( 1, Bytes( 3000, 1 ).data(), 3000 );
		const size_t first = sender.Message( message );
		sender.Repeat();
		Expect( sender.Message( again ) == first && memcmp( message, again, first ) == 0, "Repeat gives the same message" );
		Expect( sender.Message( again ) > 0 && memcmp( message, again, 2 ) != 0, "then the next one" );
	}

	// lost messages: what arrives is always a packet that was sent
	{
		std::mt19937 random( 1 );
		vhPacketSender sender;
		vhPacketReceiver receiver;
		int arrived = 0, last = -1;
		bool good = true;
		for ( int i = 0; i < 20000; i++ ) {
			std::vector< uint8_t > data = Bytes( 4 + random() % 4000, i );
			memcpy( data.data(), &i, 4 );
			sender.Push( 9, data.data(), data.size() );
			while ( size_t size = sender.Message( message ) ) {
				if ( random() % 5 != 0 ) {
					good = good && receiver.Message( message, size );
				}
			}
			while ( receiver.Pop( packet ) ) {
				int index;
				memcpy( &index, packet.data.data(), 4 );
				std::vector< uint8_t > wanted = Bytes( packet.data.size(), index );
				memcpy( wanted.data(), &index, 4 );
				good = good && index > last && packet.data == wanted;
				last = index;
				arrived++;
			}
		}
		Expect( good, "lossy: only whole packets, in order" );
		Expect( arrived > 8000 && arrived < 16000, "lossy: some arrive, some do not" );
	}

	// limits
	{
		vhPacketSender sender;
		Expect( !sender.Push( 1, message, 0 ), "no empty packet" );
		std::vector< uint8_t > big( VH_PACKET_SIZE + 1 );
		Expect( !sender.Push( 1, big.data(), big.size() ), "no packet over the limit" );
		int pushed = 0;
		while ( pushed < 100000 && sender.Push( 1, big.data(), VH_PACKET_SIZE ) ) {
			pushed++;
		}
		Expect( pushed == VH_QUEUE_BYTES / VH_PACKET_SIZE, "a queue holds so many bytes" );
	}

	// noise, plain and dressed as a message
	{
		std::mt19937 random( 2 );
		vhPacketReceiver receiver;
		std::vector< uint8_t > heap;
		for ( int i = 0; i < 300000; i++ ) {
			heap.resize( random() % ( VH_MESSAGE_SIZE + 1 ) );
			for ( uint8_t& b : heap ) {
				b = static_cast< uint8_t >( random() );
			}
			if ( heap.size() >= 12 && i % 2 ) {
				VH_Put16( &heap[ 0 ], i / 2 );
				VH_Put16( &heap[ 6 ], random() % ( VH_PACKET_SIZE + 2 ) );
				VH_Put16( &heap[ 8 ], random() % 4 ? 0 : random() % 2000 );
				VH_Put16( &heap[ 10 ], random() % 1100 );
			}
			receiver.Message( heap.data(), heap.size() );
			while ( i % 1000 == 0 && receiver.Pop( packet ) ) {
				Expect( !packet.data.empty() && packet.data.size() <= VH_PACKET_SIZE, "noise: packet size" );
			}
		}
	}

	if ( failures == 0 ) {
		std::printf( "valhalla packets: ok\n" );
	}
	return failures == 0 ? 0 : 1;
}
