// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef __VH_PACKETS_H__
#define __VH_PACKETS_H__

#include <deque>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <utility>
#include <vector>

/*
The engine's packets inside a Valhalla session's messages. A message (a player's command, or
an event to a player) holds at most 1024 bytes and a packet up to 16384, so packets are cut
into pieces and small ones share a message:

  message: number (16 bits), then pieces
  piece:   client port, packet number, packet size, offset, piece size (16 bits each), bytes

A player's command that is late is replaced by a copy of the one before, and some are skipped:
the message number tells a copy, and a packet that misses a piece is dropped whole. The engine
expects that of a network. All of it comes from another machine, so every number is checked.
*/

#define VH_MESSAGE_SIZE		1024
#define VH_PACKET_SIZE		16384
#define VH_QUEUE_BYTES		( 256 * 1024 )	// waiting per player and direction; more is dropped
#define VH_QUEUE_PACKETS	1024

struct vhPacket_t {
	uint16_t				port;
	std::vector< uint8_t >	data;
};

inline void VH_Put16( uint8_t* out, size_t value ) {
	out[ 0 ] = static_cast< uint8_t >( value );
	out[ 1 ] = static_cast< uint8_t >( value >> 8 );
}

inline uint16_t VH_Get16( const uint8_t* in ) {
	return static_cast< uint16_t >( in[ 0 ] | ( in[ 1 ] << 8 ) );
}

class vhPacketQueue {
public:
	bool Push( uint16_t port, const void* data, size_t size ) {
		if ( size == 0 || size > VH_PACKET_SIZE || bytes + size > VH_QUEUE_BYTES || packets.size() >= VH_QUEUE_PACKETS ) {
			return false;
		}
		const uint8_t* from = static_cast< const uint8_t* >( data );
		packets.push_back( { port, std::vector< uint8_t >( from, from + size ) } );
		bytes += size;
		return true;
	}

	bool Pop( vhPacket_t& packet ) {
		if ( packets.empty() ) {
			return false;
		}
		packet = std::move( packets.front() );
		packets.pop_front();
		bytes -= packet.data.size();
		return true;
	}

	const vhPacket_t* Front( void ) const { return packets.empty() ? NULL : &packets.front(); }

private:
	std::deque< vhPacket_t >	packets;
	size_t						bytes = 0;
};

class vhPacketSender {
public:
	enum { MESSAGE_HEADER = 2, PIECE_HEADER = 10 };

	bool Push( uint16_t port, const void* data, size_t size ) { return queue.Push( port, data, size ); }

	// the next message, 0 if nothing waits; the caller sends it or calls Repeat
	size_t Message( uint8_t out[ VH_MESSAGE_SIZE ] ) {
		if ( last != 0 && repeat ) {
			repeat = false;
			memcpy( out, message, last );
			return last;
		}
		size_t length = MESSAGE_HEADER;
		while ( const vhPacket_t* packet = queue.Front() ) {
			if ( length + PIECE_HEADER >= VH_MESSAGE_SIZE ) {
				break;
			}
			const size_t left = packet->data.size() - offset;
			const size_t room = VH_MESSAGE_SIZE - length - PIECE_HEADER;
			const size_t size = left < room ? left : room;
			VH_Put16( message + length, packet->port );
			VH_Put16( message + length + 2, packetNumber );
			VH_Put16( message + length + 4, packet->data.size() );
			VH_Put16( message + length + 6, offset );
			VH_Put16( message + length + 8, size );
			memcpy( message + length + PIECE_HEADER, packet->data.data() + offset, size );
			length += PIECE_HEADER + size;
			offset += size;
			if ( offset == packet->data.size() ) {
				vhPacket_t sent;
				queue.Pop( sent );
				offset = 0;
				packetNumber++;
			}
		}
		if ( length == MESSAGE_HEADER ) {
			last = 0;
			return 0;
		}
		VH_Put16( message, messageNumber++ );
		last = length;
		memcpy( out, message, length );
		return length;
	}

	// the last message was not taken: Message gives it again
	void Repeat( void ) { repeat = true; }

private:
	vhPacketQueue	queue;
	size_t			offset = 0;
	size_t			last = 0;
	uint16_t		packetNumber = 0;
	uint16_t		messageNumber = 0;
	bool			repeat = false;
	uint8_t			message[ VH_MESSAGE_SIZE ];
};

class vhPacketReceiver {
public:
	// false if the message is not one of ours; the packets before the fault are kept
	bool Message( const uint8_t* in, size_t size ) {
		if ( size < vhPacketSender::MESSAGE_HEADER || size > VH_MESSAGE_SIZE ) {
			return false;
		}
		const uint16_t number = VH_Get16( in );
		if ( started && static_cast< int16_t >( number - messageNumber ) <= 0 ) {
			return true;	// a copy
		}
		started = true;
		messageNumber = number;

		size_t at = vhPacketSender::MESSAGE_HEADER;
		while ( at < size ) {
			if ( size - at < vhPacketSender::PIECE_HEADER ) {
				return false;
			}
			const uint16_t port = VH_Get16( in + at );
			const uint16_t packet = VH_Get16( in + at + 2 );
			const size_t total = VH_Get16( in + at + 4 );
			const size_t offset = VH_Get16( in + at + 6 );
			const size_t length = VH_Get16( in + at + 8 );
			at += vhPacketSender::PIECE_HEADER;
			if ( length == 0 || length > size - at || total > VH_PACKET_SIZE || offset + length > total ) {
				return false;
			}
			if ( offset == 0 ) {
				partial.clear();
				partialTotal = total;
				partialNumber = packet;
				partialPort = port;
			}
			if ( offset == partial.size() && packet == partialNumber && total == partialTotal && port == partialPort ) {
				partial.insert( partial.end(), in + at, in + at + length );
				if ( partial.size() == total ) {
					queue.Push( port, partial.data(), total );
					partial.clear();
					partialTotal = 0;
				}
			} else {
				partial.clear();	// a piece is missing
				partialTotal = 0;
			}
			at += length;
		}
		return true;
	}

	bool Pop( vhPacket_t& packet ) { return queue.Pop( packet ); }

private:
	vhPacketQueue			queue;
	std::vector< uint8_t >	partial;
	size_t					partialTotal = 0;
	uint16_t				partialNumber = 0;
	uint16_t				partialPort = 0;
	uint16_t				messageNumber = 0;
	bool					started = false;
};

#endif /* !__VH_PACKETS_H__ */
