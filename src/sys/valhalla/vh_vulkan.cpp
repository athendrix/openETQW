// SPDX-License-Identifier: GPL-3.0-or-later
/*
Vulkan for a Valhalla ROM: the part of the API the renderer uses (VulkanBackend.cpp),
implemented on Valhalla's WebGPU. The renderer is the desktop's, unchanged; it gets these
functions from SDL_Vulkan_GetVkGetInstanceProcAddr (vh_sdl.cpp).

How the two differ, and what happens here:

  - Memory. A Vulkan buffer is a range of memory the program may keep mapped. Device-local
    buffers are WebGPU buffers. A host-visible one is ordinary memory, with a WebGPU buffer
    behind it when draws read it; each command buffer notes which bytes its draws read, and
    they are written to the WebGPU buffer just before it is submitted. Copies out of
    host-visible memory become queue writes when they are recorded, which is before
    anything recorded later can be submitted.
  - Combined image samplers, push constants, a vertex format and viewports that point down:
    valhalla/build_shaders.py lists the rules both sides follow.
  - Bind groups. WebGPU's layouts name each texture's dimension, Vulkan's don't, so layouts
    are made from what the shaders declare (Reflect), and a descriptor set gets a bind group
    for each layout it is used with.
  - Pipelines. Depth bias is dynamic in Vulkan and fixed in WebGPU: a pipeline is made for
    each bias it is drawn with, on first use.
  - vkCmdClearAttachments and vkCmdBlitImage are draws.
  - The swapchain is one texture of ours, copied to Valhalla's frame when presented, since
    the renderer also reads it back (_currentRender).
  - Barriers, fences and semaphores have nothing to do.

Not here, and reported as missing: ray tracing, wireframe, screenshots by vkCmdCopyImage-
ToBuffer, image view swizzles (the renderer decodes those block formats itself).
*/

#include "../../framework/precompiled.h"
#pragma hdrstop

#include <map>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>
#include <valhalla.h>
#include <valhalla_webgpu.h>

#include "vh_public.h"

namespace {

WGPUDevice device = NULL;
WGPUQueue queue = NULL;

const uint32_t PUSH_BYTES = 256;		// one draw's constants: vhFlip, then the push constants
const uint32_t PUSH_CONSTANTS_AT = 16;
const uint32_t PUSH_BLOCK_DRAWS = 4096;	// draws per uniform buffer
const int PUSH_SET = 2;
const int MAX_SETS = 3;
const int MAX_BINDINGS = 8;

/*
===============================================================================

	Objects

A Vulkan handle is a pointer to one of these (VK_USE_64_BIT_PTR_DEFINES makes every
handle a pointer, as on 64-bit machines).

===============================================================================
*/

struct vhMemory_t {
	VkDeviceSize	size;
	byte*			host;		// NULL: device-local
};

struct vhBuffer_t {
	VkDeviceSize		size;
	WGPUBufferUsage		usage;
	vhMemory_t*			memory;
	VkDeviceSize		offset;
	WGPUBuffer			gpu;
	int					serial;		// for bind groups that point at a recreated buffer

	byte* Host() const { return memory != NULL && memory->host != NULL ? memory->host + offset : NULL; }
};

struct vhImage_t {
	WGPUTexture			texture;
	WGPUTextureFormat	format;
	uint32_t			width, height, mips, layers, samples;
	bool				ownedBySwapchain;
};

struct vhView_t {
	WGPUTextureView		view;
	vhImage_t*			image;
	bool				cube;
};

struct vhSampler_t {
	WGPUSampler			sampler;
};

struct vhBindingInfo_t {
	enum kind_t { NONE, TEXTURE, SAMPLER, UNIFORM } kind;
	bool				cube;
	WGPUShaderStage		stages;
};

// one set's bindings as the shaders declare them, by WebGPU binding number
struct vhSetInfo_t {
	vhBindingInfo_t		bindings[ MAX_BINDINGS * 2 ];
	vhSetInfo_t() { memset( bindings, 0, sizeof( bindings ) ); }
};

struct vhLayout_t {
	vhSetInfo_t			info;
	WGPUBindGroupLayout	layout;
	bool				empty;
	WGPUBindGroup		emptyGroup;
};

struct vhShader_t {
	std::vector< uint32_t >	words;
	vhSetInfo_t			sets[ MAX_SETS ];
	WGPUShaderModule	module;
};

struct vhDescriptorBinding_t {
	vhView_t*			view;
	vhSampler_t*		sampler;
	vhBuffer_t*			buffer;
	VkDeviceSize		offset, range;
};

struct vhDescriptorSet_t {
	vhDescriptorBinding_t	bindings[ MAX_BINDINGS ];
	std::vector< std::pair< vhLayout_t*, WGPUBindGroup > > groups;
	void Drop() {
		for ( size_t i = 0; i < groups.size(); i++ ) {
			wgpuBindGroupRelease( groups[ i ].second );
		}
		groups.clear();
	}
};

struct vhDescriptorPool_t {
	std::vector< vhDescriptorSet_t* > sets;
	uint32_t			maxSets;
};

struct vhVariant_t {
	int32_t				bias;
	float				slope, clamp;
	WGPURenderPipeline	pipeline;
};

struct vhPipeline_t {
	WGPUShaderModule	vertex, fragment;
	bool				hasConstant;
	WGPUConstantEntry	constant;
	std::vector< WGPUVertexAttribute > attributes[ 4 ];
	WGPUVertexBufferLayout buffers[ 4 ];
	uint32_t			strides[ 4 ];
	int					numBuffers;
	WGPUPrimitiveState	primitive;
	bool				fan;
	WGPUDepthStencilState depthStencil;
	bool				hasDepthStencil;
	bool				depthBias;
	uint32_t			samples;
	WGPUColorTargetState target;
	WGPUBlendState		blend;
	bool				hasBlend, hasTarget;
	uint32_t			stencilReference;
	bool				hasStencil;
	vhLayout_t*			sets[ MAX_SETS ];
	WGPUPipelineLayout	layout;
	std::vector< vhVariant_t > variants;
};

struct vhPushBlock_t {
	WGPUBuffer			buffer;
	WGPUBindGroup		group;
};

struct vhRange_t {
	vhBuffer_t*			buffer;
	VkDeviceSize		low, high;
};

struct vhCommandBuffer_t {
	WGPUCommandEncoder		encoder;
	WGPURenderPassEncoder	pass;
	WGPUTextureFormat		colorFormat, depthFormat;
	uint32_t				passSamples, passWidth, passHeight;

	vhPipeline_t*			pipeline;
	vhDescriptorSet_t*		sets[ MAX_SETS ];
	uint32_t				dynamicOffsets[ MAX_SETS ];
	vhBuffer_t*				vertexBuffers[ 4 ];
	VkDeviceSize			vertexOffsets[ 4 ];
	vhBuffer_t*				indexBuffer;
	VkDeviceSize			indexOffset;
	bool					index32;
	float					biasConstant, biasClamp, biasSlope;
	VkViewport				viewport;
	VkRect2D				scissor;
	byte					push[ PUSH_BYTES ];

	// what the pass was last told
	WGPURenderPipeline		setPipeline;
	WGPUBindGroup			setGroups[ MAX_SETS ];
	uint32_t				setOffsets[ MAX_SETS ];
	bool					pushDirty, viewportDirty, scissorDirty, vertexDirty, indexDirty;
	bool					scissorEmpty;
	WGPUBuffer				fanIndexes;

	std::vector< byte >		pushData;			// PUSH_BYTES per draw, this submission's
	std::vector< vhPushBlock_t > pushBlocks;
	std::vector< vhRange_t > ranges;			// host-visible bytes the draws read
};

struct vhCommandPool_t {
	std::vector< vhCommandBuffer_t* > buffers;
};

struct vhSwapchain_t {
	vhImage_t			image;
	vhView_t			view;
};

template< typename T, typename H > T* From( H handle ) {
	return reinterpret_cast< T* >( handle );
}

template< typename H, typename T > H To( T* object ) {
	return reinterpret_cast< H >( object );
}

void WarnOnce( const char* what ) {
	static std::map< std::string, bool > seen;
	if ( !seen[ what ] ) {
		seen[ what ] = true;
		common->Warning( "WebGPU: %s", what );
	}
}

/*
===============================================================================

	Formats and enums

===============================================================================
*/

struct vhFormat_t {
	WGPUTextureFormat	format;
	uint32_t			blockBytes;
	uint32_t			blockSize;
};

vhFormat_t Format( VkFormat format ) {
	switch ( format ) {
		case VK_FORMAT_R8G8B8A8_UNORM:		return { WGPUTextureFormat_RGBA8Unorm, 4, 1 };
		case VK_FORMAT_R8G8B8A8_SRGB:		return { WGPUTextureFormat_RGBA8UnormSrgb, 4, 1 };
		case VK_FORMAT_B8G8R8A8_UNORM:		return { WGPUTextureFormat_BGRA8Unorm, 4, 1 };
		case VK_FORMAT_D32_SFLOAT_S8_UINT:	return { WGPUTextureFormat_Depth24PlusStencil8, 0, 1 };
		case VK_FORMAT_D24_UNORM_S8_UINT:	return { WGPUTextureFormat_Depth24PlusStencil8, 0, 1 };
		case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
		case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: return { WGPUTextureFormat_BC1RGBAUnorm, 8, 4 };
		case VK_FORMAT_BC2_UNORM_BLOCK:		return { WGPUTextureFormat_BC2RGBAUnorm, 16, 4 };
		case VK_FORMAT_BC3_UNORM_BLOCK:		return { WGPUTextureFormat_BC3RGBAUnorm, 16, 4 };
		default:							return { WGPUTextureFormat_Undefined, 0, 1 };
	}
}

vhFormat_t FormatOf( WGPUTextureFormat format ) {
	switch ( format ) {
		case WGPUTextureFormat_BC1RGBAUnorm: return { format, 8, 4 };
		case WGPUTextureFormat_BC2RGBAUnorm:
		case WGPUTextureFormat_BC3RGBAUnorm: return { format, 16, 4 };
		default:							return { format, 4, 1 };
	}
}

WGPUVertexFormat VertexFormat( VkFormat format ) {
	switch ( format ) {
		case VK_FORMAT_R32G32_SFLOAT:		return WGPUVertexFormat_Float32x2;
		case VK_FORMAT_R32G32B32_SFLOAT:	return WGPUVertexFormat_Float32x3;
		case VK_FORMAT_R32G32B32A32_SFLOAT:	return WGPUVertexFormat_Float32x4;
		case VK_FORMAT_R8G8B8A8_UNORM:		return WGPUVertexFormat_Unorm8x4;
		case VK_FORMAT_R8G8B8A8_UINT:		return WGPUVertexFormat_Uint8x4;
		case VK_FORMAT_R8_UINT:				return WGPUVertexFormat_Uint8;
		case VK_FORMAT_R16G16_SNORM:		return WGPUVertexFormat_Snorm16x2;
		case VK_FORMAT_R16G16_SSCALED:		return WGPUVertexFormat_Sint16x2;	// build_shaders.py
		default:							return static_cast< WGPUVertexFormat >( 0 );
	}
}

WGPUCompareFunction Compare( VkCompareOp op ) {
	switch ( op ) {
		case VK_COMPARE_OP_NEVER:				return WGPUCompareFunction_Never;
		case VK_COMPARE_OP_LESS:				return WGPUCompareFunction_Less;
		case VK_COMPARE_OP_EQUAL:				return WGPUCompareFunction_Equal;
		case VK_COMPARE_OP_LESS_OR_EQUAL:		return WGPUCompareFunction_LessEqual;
		case VK_COMPARE_OP_GREATER:				return WGPUCompareFunction_Greater;
		case VK_COMPARE_OP_NOT_EQUAL:			return WGPUCompareFunction_NotEqual;
		case VK_COMPARE_OP_GREATER_OR_EQUAL:	return WGPUCompareFunction_GreaterEqual;
		default:								return WGPUCompareFunction_Always;
	}
}

WGPUStencilOperation StencilOp( VkStencilOp op ) {
	switch ( op ) {
		case VK_STENCIL_OP_ZERO:				return WGPUStencilOperation_Zero;
		case VK_STENCIL_OP_REPLACE:				return WGPUStencilOperation_Replace;
		case VK_STENCIL_OP_INCREMENT_AND_CLAMP:	return WGPUStencilOperation_IncrementClamp;
		case VK_STENCIL_OP_DECREMENT_AND_CLAMP:	return WGPUStencilOperation_DecrementClamp;
		case VK_STENCIL_OP_INVERT:				return WGPUStencilOperation_Invert;
		case VK_STENCIL_OP_INCREMENT_AND_WRAP:	return WGPUStencilOperation_IncrementWrap;
		case VK_STENCIL_OP_DECREMENT_AND_WRAP:	return WGPUStencilOperation_DecrementWrap;
		default:								return WGPUStencilOperation_Keep;
	}
}

WGPUBlendFactor Factor( VkBlendFactor factor ) {
	switch ( factor ) {
		case VK_BLEND_FACTOR_ZERO:					return WGPUBlendFactor_Zero;
		case VK_BLEND_FACTOR_SRC_COLOR:				return WGPUBlendFactor_Src;
		case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR:	return WGPUBlendFactor_OneMinusSrc;
		case VK_BLEND_FACTOR_DST_COLOR:				return WGPUBlendFactor_Dst;
		case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR:	return WGPUBlendFactor_OneMinusDst;
		case VK_BLEND_FACTOR_SRC_ALPHA:				return WGPUBlendFactor_SrcAlpha;
		case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:	return WGPUBlendFactor_OneMinusSrcAlpha;
		case VK_BLEND_FACTOR_DST_ALPHA:				return WGPUBlendFactor_DstAlpha;
		case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA:	return WGPUBlendFactor_OneMinusDstAlpha;
		case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE:	return WGPUBlendFactor_SrcAlphaSaturated;
		default:									return WGPUBlendFactor_One;
	}
}

WGPUBlendOperation BlendOp( VkBlendOp op ) {
	switch ( op ) {
		case VK_BLEND_OP_SUBTRACT:			return WGPUBlendOperation_Subtract;
		case VK_BLEND_OP_REVERSE_SUBTRACT:	return WGPUBlendOperation_ReverseSubtract;
		case VK_BLEND_OP_MIN:				return WGPUBlendOperation_Min;
		case VK_BLEND_OP_MAX:				return WGPUBlendOperation_Max;
		default:							return WGPUBlendOperation_Add;
	}
}

/*
===============================================================================

	Buffers

===============================================================================
*/

WGPUBuffer NewBuffer( uint64_t size, WGPUBufferUsage usage ) {
	WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
	descriptor.size = ( Max< uint64_t >( size, 4 ) + 3 ) & ~3ull;
	descriptor.usage = usage | WGPUBufferUsage_CopyDst;
	return wgpuDeviceCreateBuffer( device, &descriptor );
}

WGPUBuffer GpuBuffer( vhBuffer_t* buffer ) {
	if ( buffer->gpu == NULL ) {
		buffer->gpu = NewBuffer( buffer->size, buffer->usage );
	}
	return buffer->gpu;
}

// WebGPU writes whole 32-bit words; the bytes beside an odd range come from the host copy
void WriteFromHost( vhBuffer_t* target, uint64_t offset, const byte* data, uint64_t bytes ) {
	if ( bytes == 0 ) {
		return;
	}
	if ( ( offset & 3 ) != 0 ) {
		WarnOnce( "a buffer update that starts inside a word was dropped" );
		return;
	}
	const uint64_t whole = bytes & ~3ull;
	if ( whole != 0 ) {
		wgpuQueueWriteBuffer( queue, GpuBuffer( target ), offset, data, static_cast< size_t >( whole ) );
	}
	if ( whole != bytes ) {
		byte last[ 4 ] = { 0, 0, 0, 0 };
		memcpy( last, data + whole, static_cast< size_t >( bytes - whole ) );
		wgpuQueueWriteBuffer( queue, GpuBuffer( target ), offset + whole, last, 4 );
	}
}

void NoteRead( vhCommandBuffer_t* cmd, vhBuffer_t* buffer, VkDeviceSize low, VkDeviceSize high ) {
	if ( buffer->Host() == NULL || low >= high ) {
		return;
	}
	low &= ~static_cast< VkDeviceSize >( 3 );
	high = Min( ( high + 3 ) & ~static_cast< VkDeviceSize >( 3 ), buffer->size );
	for ( size_t i = 0; i < cmd->ranges.size(); i++ ) {
		vhRange_t& range = cmd->ranges[ i ];
		if ( range.buffer == buffer ) {
			range.low = Min( range.low, low );
			range.high = Max( range.high, high );
			return;
		}
	}
	cmd->ranges.push_back( { buffer, low, high } );
}

/*
===============================================================================

	Shaders

===============================================================================
*/

// the resources a module declares, from its SPIR-V
void Reflect( vhShader_t* shader ) {
	struct type_t {
		int op, dim, pointee, storage;
	};
	std::map< uint32_t, type_t > types;
	std::map< uint32_t, int > sets, slots;
	const std::vector< uint32_t >& w = shader->words;
	WGPUShaderStage stage = WGPUShaderStage_Fragment;
	for ( size_t at = 5; at < w.size(); ) {
		const uint32_t op = w[ at ] & 0xffff, count = w[ at ] >> 16;
		if ( count == 0 || at + count > w.size() ) {
			break;
		}
		const uint32_t* a = &w[ at + 1 ];
		switch ( op ) {
			case 15:	// OpEntryPoint
				stage = a[ 0 ] == 0 ? WGPUShaderStage_Vertex : WGPUShaderStage_Fragment;
				break;
			case 25:	// OpTypeImage
				types[ a[ 0 ] ] = { 25, static_cast< int >( a[ 2 ] ), 0, 0 };
				break;
			case 26:	// OpTypeSampler
				types[ a[ 0 ] ] = { 26, 0, 0, 0 };
				break;
			case 32:	// OpTypePointer
				types[ a[ 0 ] ] = { 32, 0, static_cast< int >( a[ 2 ] ), static_cast< int >( a[ 1 ] ) };
				break;
			case 71:	// OpDecorate
				if ( a[ 1 ] == 34 ) {
					sets[ a[ 0 ] ] = a[ 2 ];
				} else if ( a[ 1 ] == 33 ) {
					slots[ a[ 0 ] ] = a[ 2 ];
				}
				break;
			case 59: {	// OpVariable
				if ( slots.count( a[ 1 ] ) == 0 ) {
					break;
				}
				const int set = sets[ a[ 1 ] ], slot = slots[ a[ 1 ] ];
				if ( set >= MAX_SETS || slot >= MAX_BINDINGS * 2 ) {
					WarnOnce( "a shader uses a set or binding out of range" );
					break;
				}
				const type_t pointee = types[ types[ a[ 0 ] ].pointee ];
				vhBindingInfo_t& binding = shader->sets[ set ].bindings[ slot ];
				binding.stages = stage;
				if ( pointee.op == 25 ) {
					binding.kind = vhBindingInfo_t::TEXTURE;
					binding.cube = pointee.dim == 3;
				} else if ( pointee.op == 26 ) {
					binding.kind = vhBindingInfo_t::SAMPLER;
				} else {
					binding.kind = vhBindingInfo_t::UNIFORM;
				}
				break;
			}
			default:
				break;
		}
		at += count;
	}
}

WGPUShaderModule NewWgslModule( const char* text ) {
	WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
	source.code.data = text;
	source.code.length = strlen( text );
	WGPUShaderModuleDescriptor descriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	descriptor.nextInChain = &source.chain;
	return wgpuDeviceCreateShaderModule( device, &descriptor );
}

/*
===============================================================================

	Bind group layouts and bind groups

===============================================================================
*/

// a texture and sampler of each kind, for bindings nobody wrote
vhView_t* fallbackViews[ 2 ];
vhSampler_t* fallbackSampler;

vhLayout_t* Layout( const vhSetInfo_t& info ) {
	static std::vector< vhLayout_t* > layouts;
	for ( size_t i = 0; i < layouts.size(); i++ ) {
		if ( memcmp( &layouts[ i ]->info, &info, sizeof( info ) ) == 0 ) {
			return layouts[ i ];
		}
	}
	vhLayout_t* layout = new vhLayout_t;
	layout->info = info;
	layout->emptyGroup = NULL;
	WGPUBindGroupLayoutEntry entries[ MAX_BINDINGS * 2 ];
	size_t count = 0;
	for ( int slot = 0; slot < MAX_BINDINGS * 2; slot++ ) {
		const vhBindingInfo_t& binding = info.bindings[ slot ];
		if ( binding.kind == vhBindingInfo_t::NONE ) {
			continue;
		}
		WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
		entry.binding = slot;
		entry.visibility = binding.stages;
		if ( binding.kind == vhBindingInfo_t::TEXTURE ) {
			entry.texture.sampleType = WGPUTextureSampleType_Float;
			entry.texture.viewDimension = binding.cube ? WGPUTextureViewDimension_Cube : WGPUTextureViewDimension_2D;
		} else if ( binding.kind == vhBindingInfo_t::SAMPLER ) {
			entry.sampler.type = WGPUSamplerBindingType_Filtering;
		} else {
			entry.buffer.type = WGPUBufferBindingType_Uniform;
			entry.buffer.hasDynamicOffset = true;
		}
		entries[ count++ ] = entry;
	}
	WGPUBindGroupLayoutDescriptor descriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
	descriptor.entryCount = count;
	descriptor.entries = entries;
	layout->layout = wgpuDeviceCreateBindGroupLayout( device, &descriptor );
	layout->empty = count == 0;
	if ( layout->empty ) {
		WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		group.layout = layout->layout;
		layout->emptyGroup = wgpuDeviceCreateBindGroup( device, &group );
	}
	layouts.push_back( layout );
	return layout;
}

// every pipeline's set 2: one uniform block with a dynamic offset, both stages
vhLayout_t* PushLayout( void ) {
	vhSetInfo_t info;
	info.bindings[ 0 ].kind = vhBindingInfo_t::UNIFORM;
	info.bindings[ 0 ].stages = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
	return Layout( info );
}

WGPUBindGroup Group( vhDescriptorSet_t* set, vhLayout_t* layout ) {
	for ( size_t i = 0; i < set->groups.size(); i++ ) {
		if ( set->groups[ i ].first == layout ) {
			return set->groups[ i ].second;
		}
	}
	WGPUBindGroupEntry entries[ MAX_BINDINGS * 2 ];
	size_t count = 0;
	for ( int slot = 0; slot < MAX_BINDINGS * 2; slot++ ) {
		const vhBindingInfo_t& wanted = layout->info.bindings[ slot ];
		if ( wanted.kind == vhBindingInfo_t::NONE ) {
			continue;
		}
		WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
		entry.binding = slot;
		const vhDescriptorBinding_t& have = set->bindings[ wanted.kind == vhBindingInfo_t::UNIFORM ? slot : slot / 2 ];
		if ( wanted.kind == vhBindingInfo_t::TEXTURE ) {
			const vhView_t* view = have.view;
			if ( view == NULL || view->view == NULL || view->cube != wanted.cube ) {
				view = fallbackViews[ wanted.cube ? 1 : 0 ];
			}
			entry.textureView = view->view;
		} else if ( wanted.kind == vhBindingInfo_t::SAMPLER ) {
			entry.sampler = ( have.sampler != NULL ? have.sampler : fallbackSampler )->sampler;
		} else {
			if ( have.buffer == NULL ) {
				WarnOnce( "a uniform buffer was not bound" );
				return NULL;
			}
			entry.buffer = GpuBuffer( have.buffer );
			entry.offset = have.offset;
			entry.size = have.range;
		}
		entries[ count++ ] = entry;
	}
	WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	descriptor.layout = layout->layout;
	descriptor.entryCount = count;
	descriptor.entries = entries;
	const WGPUBindGroup group = wgpuDeviceCreateBindGroup( device, &descriptor );
	set->groups.push_back( std::make_pair( layout, group ) );
	return group;
}

/*
===============================================================================

	Draws of our own: clears and blits

===============================================================================
*/

const char* const CLEAR_WGSL =
	"struct Clear { color: vec4<f32>, depth: vec4<f32> }\n"
	"@group(0) @binding(0) var<uniform> clear: Clear;\n"
	"@vertex fn vs( @builtin(vertex_index) i: u32 ) -> @builtin(position) vec4<f32> {\n"
	"	return vec4<f32>( f32( i32( i & 1u ) * 4 - 1 ), f32( i32( i >> 1u ) * 4 - 1 ), clear.depth.x, 1.0 );\n"
	"}\n"
	"@fragment fn fs() -> @location(0) vec4<f32> { return clear.color; }\n";

const char* const BLIT_WGSL =
	"@group(0) @binding(0) var image: texture_2d<f32>;\n"
	"@group(0) @binding(1) var smooth_: sampler;\n"
	"struct Out { @builtin(position) position: vec4<f32>, @location(0) uv: vec2<f32> }\n"
	"@vertex fn vs( @builtin(vertex_index) i: u32 ) -> Out {\n"
	"	let p = vec2<f32>( f32( ( i & 1u ) * 2u ), f32( ( i >> 1u ) * 2u ) );\n"
	"	return Out( vec4<f32>( p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0 ), p );\n"
	"}\n"
	"@fragment fn fs( in: Out ) -> @location(0) vec4<f32> { return textureSampleLevel( image, smooth_, in.uv, 0.0 ); }\n";

WGPUPipelineLayout SingleLayout( vhLayout_t* layout ) {
	WGPUPipelineLayoutDescriptor descriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	descriptor.bindGroupLayoutCount = 1;
	descriptor.bindGroupLayouts = &layout->layout;
	return wgpuDeviceCreatePipelineLayout( device, &descriptor );
}

WGPURenderPipeline ClearPipeline( WGPUTextureFormat color, WGPUTextureFormat depth, uint32_t samples, VkImageAspectFlags aspects ) {
	struct entry_t {
		WGPUTextureFormat color, depth;
		uint32_t samples;
		VkImageAspectFlags aspects;
		WGPURenderPipeline pipeline;
	};
	static std::vector< entry_t > made;
	for ( size_t i = 0; i < made.size(); i++ ) {
		if ( made[ i ].color == color && made[ i ].depth == depth && made[ i ].samples == samples && made[ i ].aspects == aspects ) {
			return made[ i ].pipeline;
		}
	}
	static WGPUShaderModule module = NewWgslModule( CLEAR_WGSL );
	static WGPUPipelineLayout layout = SingleLayout( PushLayout() );
	WGPUDepthStencilState depthStencil = WGPU_DEPTH_STENCIL_STATE_INIT;
	depthStencil.format = depth;
	depthStencil.depthWriteEnabled = ( aspects & VK_IMAGE_ASPECT_DEPTH_BIT ) != 0 ? WGPUOptionalBool_True : WGPUOptionalBool_False;
	depthStencil.depthCompare = WGPUCompareFunction_Always;
	if ( ( aspects & VK_IMAGE_ASPECT_STENCIL_BIT ) != 0 ) {
		depthStencil.stencilFront.compare = WGPUCompareFunction_Always;
		depthStencil.stencilFront.passOp = WGPUStencilOperation_Replace;
		depthStencil.stencilBack = depthStencil.stencilFront;
	}
	WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
	target.format = color;
	target.writeMask = ( aspects & VK_IMAGE_ASPECT_COLOR_BIT ) != 0 ? WGPUColorWriteMask_All : WGPUColorWriteMask_None;
	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	fragment.module = module;
	fragment.entryPoint = { "fs", 2 };
	fragment.targetCount = 1;
	fragment.targets = &target;
	WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	descriptor.layout = layout;
	descriptor.vertex.module = module;
	descriptor.vertex.entryPoint = { "vs", 2 };
	descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
	descriptor.depthStencil = depth != WGPUTextureFormat_Undefined ? &depthStencil : NULL;
	descriptor.multisample.count = samples;
	descriptor.fragment = color != WGPUTextureFormat_Undefined ? &fragment : NULL;
	const WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline( device, &descriptor );
	made.push_back( { color, depth, samples, aspects, pipeline } );
	return pipeline;
}

// draws source over the whole of target, in a pass of its own
void Blit( WGPUCommandEncoder encoder, WGPUTextureView source, WGPUTextureView target, WGPUTextureFormat format, bool smooth ) {
	static vhSetInfo_t info;
	info.bindings[ 0 ].kind = vhBindingInfo_t::TEXTURE;
	info.bindings[ 0 ].stages = WGPUShaderStage_Fragment;
	info.bindings[ 1 ].kind = vhBindingInfo_t::SAMPLER;
	info.bindings[ 1 ].stages = WGPUShaderStage_Fragment;
	static vhLayout_t* layout = Layout( info );
	static WGPUShaderModule module = NewWgslModule( BLIT_WGSL );
	static WGPUPipelineLayout pipelineLayout = SingleLayout( layout );
	static std::map< int, WGPURenderPipeline > pipelines;
	static WGPUSampler samplers[ 2 ];
	WGPUSampler& sampler = samplers[ smooth ? 1 : 0 ];
	if ( sampler == NULL ) {
		WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
		descriptor.magFilter = descriptor.minFilter = smooth ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
		descriptor.maxAnisotropy = 1;
		sampler = wgpuDeviceCreateSampler( device, &descriptor );
	}
	WGPURenderPipeline& pipeline = pipelines[ format ];
	if ( pipeline == NULL ) {
		WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
		color.format = format;
		WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
		fragment.module = module;
		fragment.entryPoint = { "fs", 2 };
		fragment.targetCount = 1;
		fragment.targets = &color;
		WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
		descriptor.layout = pipelineLayout;
		descriptor.vertex.module = module;
		descriptor.vertex.entryPoint = { "vs", 2 };
		descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
		descriptor.fragment = &fragment;
		pipeline = wgpuDeviceCreateRenderPipeline( device, &descriptor );
	}
	WGPUBindGroupEntry entries[ 2 ] = { WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT };
	entries[ 0 ].binding = 0;
	entries[ 0 ].textureView = source;
	entries[ 1 ].binding = 1;
	entries[ 1 ].sampler = sampler;
	WGPUBindGroupDescriptor groupDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	groupDescriptor.layout = layout->layout;
	groupDescriptor.entryCount = 2;
	groupDescriptor.entries = entries;
	const WGPUBindGroup group = wgpuDeviceCreateBindGroup( device, &groupDescriptor );
	WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
	color.view = target;
	color.loadOp = WGPULoadOp_Clear;
	color.storeOp = WGPUStoreOp_Store;
	WGPURenderPassDescriptor passDescriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	passDescriptor.colorAttachmentCount = 1;
	passDescriptor.colorAttachments = &color;
	const WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass( encoder, &passDescriptor );
	wgpuRenderPassEncoderSetPipeline( pass, pipeline );
	wgpuRenderPassEncoderSetBindGroup( pass, 0, group, 0, NULL );
	wgpuRenderPassEncoderDraw( pass, 3, 1, 0, 0 );
	wgpuRenderPassEncoderEnd( pass );
	wgpuRenderPassEncoderRelease( pass );
	wgpuBindGroupRelease( group );
}

/*
===============================================================================

	Drawing

===============================================================================
*/

WGPURenderPipeline Variant( vhPipeline_t* p, const vhCommandBuffer_t* cmd ) {
	const int32_t bias = p->depthBias ? idMath::Ftoi( cmd->biasConstant ) : 0;
	const float slope = p->depthBias ? cmd->biasSlope : 0.0f;
	const float clamp = p->depthBias ? cmd->biasClamp : 0.0f;
	for ( size_t i = 0; i < p->variants.size(); i++ ) {
		const vhVariant_t& v = p->variants[ i ];
		if ( v.bias == bias && v.slope == slope && v.clamp == clamp ) {
			return v.pipeline;
		}
	}
	WGPUDepthStencilState depthStencil = p->depthStencil;
	depthStencil.depthBias = bias;
	depthStencil.depthBiasSlopeScale = slope;
	depthStencil.depthBiasClamp = clamp;
	WGPUColorTargetState target = p->target;
	target.blend = p->hasBlend ? &p->blend : NULL;
	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	fragment.module = p->fragment;
	fragment.entryPoint = { "main", 4 };
	fragment.constantCount = p->hasConstant ? 1 : 0;
	fragment.constants = &p->constant;
	fragment.targetCount = p->hasTarget ? 1 : 0;
	fragment.targets = &target;
	for ( int i = 0; i < p->numBuffers; i++ ) {
		p->buffers[ i ].attributes = p->attributes[ i ].data();
		p->buffers[ i ].attributeCount = p->attributes[ i ].size();
	}
	WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	descriptor.layout = p->layout;
	descriptor.vertex.module = p->vertex;
	descriptor.vertex.entryPoint = { "main", 4 };
	descriptor.vertex.bufferCount = p->numBuffers;
	descriptor.vertex.buffers = p->buffers;
	descriptor.primitive = p->primitive;
	descriptor.depthStencil = p->hasDepthStencil ? &depthStencil : NULL;
	descriptor.multisample.count = p->samples;
	descriptor.fragment = &fragment;
	const WGPURenderPipeline pipeline = wgpuDeviceCreateRenderPipeline( device, &descriptor );
	p->variants.push_back( { bias, slope, clamp, pipeline } );
	return pipeline;
}

// room for one more draw's constants; its group and dynamic offset
WGPUBindGroup PushSlot( vhCommandBuffer_t* cmd, const void* data, size_t bytes, uint32_t& offset ) {
	const size_t draw = cmd->pushData.size() / PUSH_BYTES;
	const size_t block = draw / PUSH_BLOCK_DRAWS;
	offset = static_cast< uint32_t >( draw % PUSH_BLOCK_DRAWS ) * PUSH_BYTES;
	if ( block == cmd->pushBlocks.size() ) {
		vhPushBlock_t made;
		made.buffer = NewBuffer( PUSH_BLOCK_DRAWS * PUSH_BYTES, WGPUBufferUsage_Uniform );
		WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
		entry.binding = 0;
		entry.buffer = made.buffer;
		entry.size = PUSH_BYTES;
		WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
		descriptor.layout = PushLayout()->layout;
		descriptor.entryCount = 1;
		descriptor.entries = &entry;
		made.group = wgpuDeviceCreateBindGroup( device, &descriptor );
		cmd->pushBlocks.push_back( made );
	}
	cmd->pushData.resize( ( draw + 1 ) * PUSH_BYTES );
	memcpy( &cmd->pushData[ draw * PUSH_BYTES ], data, bytes );
	return cmd->pushBlocks[ block ].group;
}

void SetGroup( vhCommandBuffer_t* cmd, int index, WGPUBindGroup group, bool dynamic, uint32_t offset ) {
	if ( cmd->setGroups[ index ] == group && ( !dynamic || cmd->setOffsets[ index ] == offset ) ) {
		return;
	}
	cmd->setGroups[ index ] = group;
	cmd->setOffsets[ index ] = offset;
	wgpuRenderPassEncoderSetBindGroup( cmd->pass, index, group, dynamic ? 1 : 0, dynamic ? &offset : NULL );
}

// false: nothing would be drawn
bool PrepareDraw( vhCommandBuffer_t* cmd ) {
	vhPipeline_t* p = cmd->pipeline;
	if ( cmd->pass == NULL || p == NULL ) {
		return false;
	}
	if ( cmd->scissorDirty ) {
		cmd->scissorDirty = false;
		// WebGPU refuses a scissor outside the target; Vulkan clips it
		const int64_t x0 = Max< int64_t >( cmd->scissor.offset.x, 0 ), y0 = Max< int64_t >( cmd->scissor.offset.y, 0 );
		const int64_t x1 = Min< int64_t >( static_cast< int64_t >( cmd->scissor.offset.x ) + cmd->scissor.extent.width, cmd->passWidth );
		const int64_t y1 = Min< int64_t >( static_cast< int64_t >( cmd->scissor.offset.y ) + cmd->scissor.extent.height, cmd->passHeight );
		cmd->scissorEmpty = x1 <= x0 || y1 <= y0;
		if ( !cmd->scissorEmpty ) {
			wgpuRenderPassEncoderSetScissorRect( cmd->pass, x0, y0, x1 - x0, y1 - y0 );
		}
	}
	if ( cmd->scissorEmpty ) {
		return false;
	}
	if ( cmd->viewportDirty ) {
		cmd->viewportDirty = false;
		const VkViewport& v = cmd->viewport;
		const float height = idMath::Fabs( v.height );
		wgpuRenderPassEncoderSetViewport( cmd->pass, v.x, v.height < 0.0f ? v.y + v.height : v.y, v.width, height,
			idMath::ClampFloat( 0.0f, 1.0f, v.minDepth ), idMath::ClampFloat( 0.0f, 1.0f, v.maxDepth ) );
		float flip[ 4 ] = { 1.0f, v.height < 0.0f ? 1.0f : -1.0f, 1.0f, 1.0f };
		if ( memcmp( cmd->push, flip, sizeof( flip ) ) != 0 ) {
			memcpy( cmd->push, flip, sizeof( flip ) );
			cmd->pushDirty = true;
		}
	}
	const WGPURenderPipeline pipeline = Variant( p, cmd );
	if ( pipeline != cmd->setPipeline ) {
		cmd->setPipeline = pipeline;
		wgpuRenderPassEncoderSetPipeline( cmd->pass, pipeline );
		if ( p->hasStencil ) {
			wgpuRenderPassEncoderSetStencilReference( cmd->pass, p->stencilReference );
		}
	}
	for ( int i = 0; i < PUSH_SET; i++ ) {
		vhLayout_t* layout = p->sets[ i ];
		if ( layout->empty ) {
			SetGroup( cmd, i, layout->emptyGroup, false, 0 );
			continue;
		}
		vhDescriptorSet_t* set = cmd->sets[ i ];
		if ( set == NULL ) {
			WarnOnce( "a draw without its descriptor set was skipped" );
			return false;
		}
		const WGPUBindGroup group = Group( set, layout );
		if ( group == NULL ) {
			return false;
		}
		const bool dynamic = layout->info.bindings[ 0 ].kind == vhBindingInfo_t::UNIFORM;
		if ( dynamic ) {
			const vhDescriptorBinding_t& binding = set->bindings[ 0 ];
			const VkDeviceSize at = binding.offset + cmd->dynamicOffsets[ i ];
			NoteRead( cmd, binding.buffer, at, at + binding.range );
		}
		SetGroup( cmd, i, group, dynamic, cmd->dynamicOffsets[ i ] );
	}
	if ( cmd->pushDirty ) {
		cmd->pushDirty = false;
		uint32_t offset = 0;
		const WGPUBindGroup group = PushSlot( cmd, cmd->push, PUSH_BYTES, offset );
		SetGroup( cmd, PUSH_SET, group, true, offset );
	}
	if ( cmd->vertexDirty ) {
		cmd->vertexDirty = false;
		for ( int i = 0; i < 4; i++ ) {
			vhBuffer_t* buffer = cmd->vertexBuffers[ i ];
			if ( buffer != NULL && cmd->vertexOffsets[ i ] < buffer->size ) {
				wgpuRenderPassEncoderSetVertexBuffer( cmd->pass, i, GpuBuffer( buffer ), cmd->vertexOffsets[ i ], WGPU_WHOLE_SIZE );
			}
		}
	}
	for ( int i = 0; i < p->numBuffers; i++ ) {
		if ( cmd->vertexBuffers[ i ] == NULL ) {
			WarnOnce( "a draw without its vertex buffer was skipped" );
			return false;
		}
	}
	return true;
}

void NoteVertices( vhCommandBuffer_t* cmd, int64_t first, int64_t count ) {
	for ( int i = 0; i < cmd->pipeline->numBuffers; i++ ) {
		const VkDeviceSize start = cmd->vertexOffsets[ i ] + first * cmd->pipeline->strides[ i ];
		NoteRead( cmd, cmd->vertexBuffers[ i ], start, start + count * cmd->pipeline->strides[ i ] );
	}
}

// what our own draws change in the pass, set again before the next of the renderer's
void ForgetPassState( vhCommandBuffer_t* cmd ) {
	cmd->setPipeline = NULL;
	memset( cmd->setGroups, 0, sizeof( cmd->setGroups ) );
	cmd->pushDirty = cmd->viewportDirty = cmd->scissorDirty = cmd->vertexDirty = cmd->indexDirty = true;
	cmd->scissorEmpty = false;
}

void ReleaseEncoder( vhCommandBuffer_t* cmd ) {
	if ( cmd->pass != NULL ) {
		wgpuRenderPassEncoderEnd( cmd->pass );
		wgpuRenderPassEncoderRelease( cmd->pass );
		cmd->pass = NULL;
	}
	if ( cmd->encoder != NULL ) {
		wgpuCommandEncoderRelease( cmd->encoder );
		cmd->encoder = NULL;
	}
}

/*
===============================================================================

	Instance and device

===============================================================================
*/

char adapterName[ 256 ] = "WebGPU";
uint32_t adapterVendor = 0, adapterDevice = 0;
WGPULimits limits;

VkResult VKAPI_CALL EnumerateInstanceVersion( uint32_t* version ) {
	*version = VK_API_VERSION_1_3;
	return VK_SUCCESS;
}

VkResult FillExtensions( const char* const* names, uint32_t have, uint32_t* count, VkExtensionProperties* out ) {
	if ( out != NULL ) {
		for ( uint32_t i = 0; i < have && i < *count; i++ ) {
			memset( &out[ i ], 0, sizeof( out[ i ] ) );
			idStr::Copynz( out[ i ].extensionName, names[ i ], sizeof( out[ i ].extensionName ) );
		}
	}
	*count = have;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL EnumerateInstanceExtensionProperties( const char*, uint32_t* count, VkExtensionProperties* out ) {
	static const char* const names[] = { VK_KHR_SURFACE_EXTENSION_NAME };
	return FillExtensions( names, 1, count, out );
}

VkResult VKAPI_CALL EnumerateInstanceLayerProperties( uint32_t* count, VkLayerProperties* ) {
	*count = 0;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL CreateInstance( const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out ) {
	device = vh_gpu_device();
	if ( device == NULL ) {
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	queue = wgpuDeviceGetQueue( device );
	limits = WGPU_LIMITS_INIT;
	wgpuDeviceGetLimits( device, &limits );
	WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
	if ( wgpuAdapterGetInfo( vh_gpu_adapter(), &info ) == WGPUStatus_Success ) {
		if ( info.device.data != NULL && info.device.length > 0 && info.device.length < sizeof( adapterName ) ) {
			memcpy( adapterName, info.device.data, info.device.length );
			adapterName[ info.device.length ] = '\0';
		}
		adapterVendor = info.vendorID;
		adapterDevice = info.deviceID;
	}
	*out = To< VkInstance >( &adapterName );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyInstance( VkInstance, const VkAllocationCallbacks* ) {
}

void VKAPI_CALL DestroySurface( VkInstance, VkSurfaceKHR, const VkAllocationCallbacks* ) {
}

VkResult VKAPI_CALL EnumeratePhysicalDevices( VkInstance, uint32_t* count, VkPhysicalDevice* out ) {
	if ( out != NULL && *count > 0 ) {
		out[ 0 ] = To< VkPhysicalDevice >( &adapterName );
	}
	*count = 1;
	return VK_SUCCESS;
}

void VKAPI_CALL GetPhysicalDeviceProperties( VkPhysicalDevice, VkPhysicalDeviceProperties* out ) {
	memset( out, 0, sizeof( *out ) );
	out->apiVersion = VK_API_VERSION_1_3;
	out->vendorID = adapterVendor;
	out->deviceID = adapterDevice;
	out->deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
	idStr::Copynz( out->deviceName, adapterName, sizeof( out->deviceName ) );
	out->limits.maxImageDimension2D = limits.maxTextureDimension2D;
	out->limits.maxPushConstantsSize = PUSH_BYTES - PUSH_CONSTANTS_AT;
	out->limits.minUniformBufferOffsetAlignment = Max< uint32_t >( limits.minUniformBufferOffsetAlignment, 256 );
	out->limits.maxMemoryAllocationCount = 4096;
	const VkSampleCountFlags samples = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;	// WebGPU has no others
	out->limits.framebufferColorSampleCounts = samples;
	out->limits.framebufferDepthSampleCounts = samples;
	out->limits.framebufferStencilSampleCounts = samples;
	out->limits.maxSamplerAnisotropy = 16.0f;
}

void VKAPI_CALL GetPhysicalDeviceProperties2( VkPhysicalDevice physical, VkPhysicalDeviceProperties2* out ) {
	GetPhysicalDeviceProperties( physical, &out->properties );
	for ( VkBaseOutStructure* next = static_cast< VkBaseOutStructure* >( out->pNext ); next != NULL; next = next->pNext ) {
		if ( next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES ) {
			VkPhysicalDeviceDriverProperties* driver = reinterpret_cast< VkPhysicalDeviceDriverProperties* >( next );
			idStr::Copynz( driver->driverName, "Valhalla WebGPU", sizeof( driver->driverName ) );
			driver->driverInfo[ 0 ] = '\0';
		}
	}
}

void VKAPI_CALL GetPhysicalDeviceFormatProperties( VkPhysicalDevice, VkFormat format, VkFormatProperties* out ) {
	memset( out, 0, sizeof( *out ) );
	const vhFormat_t f = Format( format );
	if ( f.format == WGPUTextureFormat_Undefined ) {
		return;
	}
	if ( f.format == WGPUTextureFormat_Depth24PlusStencil8 ) {
		out->optimalTilingFeatures = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
		return;
	}
	if ( f.blockSize > 1 && !wgpuDeviceHasFeature( device, WGPUFeatureName_TextureCompressionBC ) ) {
		return;
	}
	out->optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
		VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
	if ( f.blockSize == 1 ) {
		out->optimalTilingFeatures |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
			VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
	}
}

void VKAPI_CALL GetPhysicalDeviceMemoryProperties( VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* out ) {
	memset( out, 0, sizeof( *out ) );
	out->memoryTypeCount = 2;
	out->memoryTypes[ 0 ].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	out->memoryTypes[ 1 ].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
		VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
	out->memoryTypes[ 1 ].heapIndex = 1;
	out->memoryHeapCount = 2;
	out->memoryHeaps[ 0 ].size = 2048ull << 20;
	out->memoryHeaps[ 0 ].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
	out->memoryHeaps[ 1 ].size = 1024ull << 20;
}

void VKAPI_CALL GetPhysicalDeviceFeatures2( VkPhysicalDevice, VkPhysicalDeviceFeatures2* out ) {
	memset( &out->features, 0, sizeof( out->features ) );
	out->features.textureCompressionBC = wgpuDeviceHasFeature( device, WGPUFeatureName_TextureCompressionBC ) ? VK_TRUE : VK_FALSE;
	out->features.robustBufferAccess = VK_TRUE;
	for ( VkBaseOutStructure* next = static_cast< VkBaseOutStructure* >( out->pNext ); next != NULL; next = next->pNext ) {
		if ( next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES ) {
			VkPhysicalDeviceVulkan13Features* f = reinterpret_cast< VkPhysicalDeviceVulkan13Features* >( next );
			f->dynamicRendering = f->synchronization2 = f->shaderDemoteToHelperInvocation = VK_TRUE;
		}
		// the portability subset's imageViewFormatSwizzle stays false: WebGPU has none
	}
}

void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties( VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* out ) {
	if ( out != NULL && *count > 0 ) {
		memset( out, 0, sizeof( *out ) );
		out->queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT;
		out->queueCount = 1;
	}
	*count = 1;
}

VkResult VKAPI_CALL EnumerateDeviceExtensionProperties( VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties* out ) {
	static const char* const names[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME, "VK_KHR_portability_subset" };
	return FillExtensions( names, 2, count, out );
}

VkResult VKAPI_CALL GetPhysicalDeviceSurfaceSupport( VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32* supported ) {
	*supported = VK_TRUE;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL GetPhysicalDeviceSurfaceCapabilities( VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* out ) {
	memset( out, 0, sizeof( *out ) );
	out->minImageCount = out->maxImageCount = 1;
	out->currentExtent.width = out->currentExtent.height = UINT32_MAX;	// whatever is asked for
	out->minImageExtent.width = out->minImageExtent.height = 1;
	out->maxImageExtent.width = out->maxImageExtent.height = 4096;
	out->maxImageArrayLayers = 1;
	out->supportedTransforms = out->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	out->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	out->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL GetPhysicalDeviceSurfaceFormats( VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkSurfaceFormatKHR* out ) {
	if ( out != NULL && *count > 0 ) {
		out[ 0 ].format = VK_FORMAT_R8G8B8A8_UNORM;
		out[ 0 ].colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	}
	*count = 1;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL GetPhysicalDeviceSurfacePresentModes( VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkPresentModeKHR* out ) {
	if ( out != NULL && *count > 0 ) {
		out[ 0 ] = VK_PRESENT_MODE_FIFO_KHR;
	}
	*count = 1;
	return VK_SUCCESS;
}

WGPUTexture NewTexture( uint32_t width, uint32_t height, uint32_t layers, uint32_t mips, uint32_t samples,
	WGPUTextureFormat format, WGPUTextureUsage usage ) {
	WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
	descriptor.usage = usage;
	descriptor.dimension = WGPUTextureDimension_2D;
	descriptor.size = { width, height, layers };
	descriptor.format = format;
	descriptor.mipLevelCount = mips;
	descriptor.sampleCount = samples;
	return wgpuDeviceCreateTexture( device, &descriptor );
}

VkResult VKAPI_CALL CreateDevice( VkPhysicalDevice, const VkDeviceCreateInfo*, const VkAllocationCallbacks*, VkDevice* out ) {
	if ( fallbackSampler == NULL ) {
		for ( int i = 0; i < 2; i++ ) {
			vhView_t* view = new vhView_t;
			view->image = NULL;
			view->cube = i == 1;
			const WGPUTexture texture = NewTexture( 1, 1, i == 1 ? 6 : 1, 1, 1, WGPUTextureFormat_RGBA8Unorm,
				WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst );
			WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			descriptor.dimension = i == 1 ? WGPUTextureViewDimension_Cube : WGPUTextureViewDimension_2D;
			view->view = wgpuTextureCreateView( texture, &descriptor );
			fallbackViews[ i ] = view;
		}
		fallbackSampler = new vhSampler_t;
		WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
		descriptor.maxAnisotropy = 1;
		fallbackSampler->sampler = wgpuDeviceCreateSampler( device, &descriptor );
	}
	*out = To< VkDevice >( &adapterName );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyDevice( VkDevice, const VkAllocationCallbacks* ) {
}

void VKAPI_CALL GetDeviceQueue( VkDevice, uint32_t, uint32_t, VkQueue* out ) {
	*out = To< VkQueue >( &adapterName );
}

VkResult VKAPI_CALL DeviceWaitIdle( VkDevice ) {
	return VK_SUCCESS;
}

VkResult VKAPI_CALL QueueWaitIdle( VkQueue ) {
	return VK_SUCCESS;
}

/*
===============================================================================

	Swapchain

===============================================================================
*/

VkResult VKAPI_CALL CreateSwapchain( VkDevice, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks*, VkSwapchainKHR* out ) {
	vhSwapchain_t* swapchain = new vhSwapchain_t;
	memset( swapchain, 0, sizeof( *swapchain ) );
	vhImage_t& image = swapchain->image;
	image.format = Format( info->imageFormat ).format;
	image.width = info->imageExtent.width;
	image.height = info->imageExtent.height;
	image.mips = image.layers = image.samples = 1;
	image.ownedBySwapchain = true;
	image.texture = NewTexture( image.width, image.height, 1, 1, 1, image.format, WGPUTextureUsage_RenderAttachment |
		WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst );
	swapchain->view.image = &image;
	swapchain->view.view = wgpuTextureCreateView( image.texture, NULL );
	*out = To< VkSwapchainKHR >( swapchain );
	return image.texture != NULL ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

void VKAPI_CALL DestroySwapchain( VkDevice, VkSwapchainKHR handle, const VkAllocationCallbacks* ) {
	vhSwapchain_t* swapchain = From< vhSwapchain_t >( handle );
	if ( swapchain != NULL ) {
		wgpuTextureViewRelease( swapchain->view.view );
		wgpuTextureDestroy( swapchain->image.texture );
		wgpuTextureRelease( swapchain->image.texture );
		delete swapchain;
	}
}

VkResult VKAPI_CALL GetSwapchainImages( VkDevice, VkSwapchainKHR handle, uint32_t* count, VkImage* out ) {
	if ( out != NULL && *count > 0 ) {
		out[ 0 ] = To< VkImage >( &From< vhSwapchain_t >( handle )->image );
	}
	*count = 1;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL AcquireNextImage( VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t* index ) {
	*index = 0;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL QueuePresent( VkQueue, const VkPresentInfoKHR* info ) {
	if ( vh_phase != VH_PHASE_RENDER ) {
		return VK_SUCCESS;	// a loading screen drawn inside valhalla_init has no frame to go to
	}
	vhSwapchain_t* swapchain = From< vhSwapchain_t >( info->pSwapchains[ 0 ] );
	WGPUCommandEncoderDescriptor descriptor = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
	const WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder( device, &descriptor );
	uint32_t width = 0, height = 0;
	vh_gpu_frame_size( &width, &height );
	Blit( encoder, swapchain->view.view, vh_gpu_frame_view(), vh_gpu_frame_format(),
		width != swapchain->image.width || height != swapchain->image.height );
	const WGPUCommandBuffer commands = wgpuCommandEncoderFinish( encoder, NULL );
	wgpuQueueSubmit( queue, 1, &commands );
	wgpuCommandBufferRelease( commands );
	wgpuCommandEncoderRelease( encoder );
	return VK_SUCCESS;
}

/*
===============================================================================

	Images, samplers, memory and buffers

===============================================================================
*/

VkResult VKAPI_CALL CreateImage( VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out ) {
	const vhFormat_t format = Format( info->format );
	if ( format.format == WGPUTextureFormat_Undefined ) {
		return VK_ERROR_FORMAT_NOT_SUPPORTED;
	}
	WGPUTextureUsage usage = 0;
	if ( ( info->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) != 0 ) {
		usage |= WGPUTextureUsage_TextureBinding;
	}
	if ( ( info->usage & ( VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT ) ) != 0 ) {
		usage |= WGPUTextureUsage_RenderAttachment;
	}
	if ( info->samples == VK_SAMPLE_COUNT_1_BIT ) {
		if ( ( info->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) != 0 ) {
			usage |= WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding;
			if ( format.blockSize == 1 && ( info->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0 ) {
				usage |= WGPUTextureUsage_RenderAttachment;	// vkCmdBlitImage draws the mip levels
			}
		}
		if ( ( info->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0 ) {
			usage |= WGPUTextureUsage_CopyDst;
		}
	}
	vhImage_t* image = new vhImage_t;
	image->format = format.format;
	image->width = info->extent.width;
	image->height = info->extent.height;
	image->mips = info->mipLevels;
	image->layers = info->arrayLayers;
	image->samples = info->samples;
	image->ownedBySwapchain = false;
	// WebGPU wants whole blocks at the top level; Vulkan pads small ones
	const uint32_t block = format.blockSize;
	image->texture = NewTexture( ( image->width + block - 1 ) / block * block, ( image->height + block - 1 ) / block * block,
		image->layers, image->mips, image->samples, image->format, usage );
	*out = To< VkImage >( image );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyImage( VkDevice, VkImage handle, const VkAllocationCallbacks* ) {
	vhImage_t* image = From< vhImage_t >( handle );
	if ( image != NULL && !image->ownedBySwapchain ) {
		wgpuTextureDestroy( image->texture );
		wgpuTextureRelease( image->texture );
		delete image;
	}
}

VkResult VKAPI_CALL CreateImageView( VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* out ) {
	vhView_t* view = new vhView_t;
	view->image = From< vhImage_t >( info->image );
	view->cube = info->viewType == VK_IMAGE_VIEW_TYPE_CUBE;
	WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	descriptor.dimension = view->cube ? WGPUTextureViewDimension_Cube : WGPUTextureViewDimension_2D;
	descriptor.baseMipLevel = info->subresourceRange.baseMipLevel;
	descriptor.mipLevelCount = info->subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS ?
		view->image->mips - descriptor.baseMipLevel : info->subresourceRange.levelCount;
	descriptor.baseArrayLayer = info->subresourceRange.baseArrayLayer;
	descriptor.arrayLayerCount = view->cube ? 6 : 1;
	view->view = wgpuTextureCreateView( view->image->texture, &descriptor );
	*out = To< VkImageView >( view );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyImageView( VkDevice, VkImageView handle, const VkAllocationCallbacks* ) {
	vhView_t* view = From< vhView_t >( handle );
	if ( view != NULL ) {
		wgpuTextureViewRelease( view->view );
		delete view;
	}
}

void VKAPI_CALL GetImageMemoryRequirements( VkDevice, VkImage handle, VkMemoryRequirements* out ) {
	const vhImage_t* image = From< vhImage_t >( handle );
	out->size = static_cast< VkDeviceSize >( image->width ) * image->height * 4 * image->layers;
	out->alignment = 256;
	out->memoryTypeBits = 1;
}

VkResult VKAPI_CALL AllocateMemory( VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* out ) {
	vhMemory_t* memory = new vhMemory_t;
	memory->size = info->allocationSize;
	memory->host = NULL;
	if ( info->memoryTypeIndex == 1 ) {
		memory->host = static_cast< byte* >( malloc( static_cast< size_t >( info->allocationSize ) ) );
		if ( memory->host == NULL ) {
			delete memory;
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		}
	}
	*out = To< VkDeviceMemory >( memory );
	return VK_SUCCESS;
}

void VKAPI_CALL FreeMemory( VkDevice, VkDeviceMemory handle, const VkAllocationCallbacks* ) {
	vhMemory_t* memory = From< vhMemory_t >( handle );
	if ( memory != NULL ) {
		free( memory->host );
		delete memory;
	}
}

VkResult VKAPI_CALL BindImageMemory( VkDevice, VkImage, VkDeviceMemory, VkDeviceSize ) {
	return VK_SUCCESS;
}

VkResult VKAPI_CALL MapMemory( VkDevice, VkDeviceMemory handle, VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out ) {
	vhMemory_t* memory = From< vhMemory_t >( handle );
	if ( memory->host == NULL ) {
		return VK_ERROR_MEMORY_MAP_FAILED;
	}
	*out = memory->host + offset;
	return VK_SUCCESS;
}

void VKAPI_CALL UnmapMemory( VkDevice, VkDeviceMemory ) {
}

VkResult VKAPI_CALL CreateBuffer( VkDevice, const VkBufferCreateInfo* info, const VkAllocationCallbacks*, VkBuffer* out ) {
	vhBuffer_t* buffer = new vhBuffer_t;
	memset( buffer, 0, sizeof( *buffer ) );
	buffer->size = info->size;
	if ( ( info->usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT ) != 0 ) {
		buffer->usage |= WGPUBufferUsage_Vertex;
	}
	if ( ( info->usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT ) != 0 ) {
		buffer->usage |= WGPUBufferUsage_Index;
	}
	if ( ( info->usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT ) != 0 ) {
		buffer->usage |= WGPUBufferUsage_Uniform;
	}
	if ( ( info->usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT ) != 0 ) {
		buffer->usage |= WGPUBufferUsage_CopySrc;
	}
	*out = To< VkBuffer >( buffer );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyBuffer( VkDevice, VkBuffer handle, const VkAllocationCallbacks* ) {
	vhBuffer_t* buffer = From< vhBuffer_t >( handle );
	if ( buffer != NULL ) {
		if ( buffer->gpu != NULL ) {
			wgpuBufferDestroy( buffer->gpu );
			wgpuBufferRelease( buffer->gpu );
		}
		delete buffer;
	}
}

void VKAPI_CALL GetBufferMemoryRequirements( VkDevice, VkBuffer handle, VkMemoryRequirements* out ) {
	out->size = ( From< vhBuffer_t >( handle )->size + 15 ) & ~15ull;
	out->alignment = 16;
	out->memoryTypeBits = 3;
}

VkResult VKAPI_CALL BindBufferMemory( VkDevice, VkBuffer handle, VkDeviceMemory memory, VkDeviceSize offset ) {
	vhBuffer_t* buffer = From< vhBuffer_t >( handle );
	buffer->memory = From< vhMemory_t >( memory );
	buffer->offset = offset;
	return VK_SUCCESS;
}

VkResult VKAPI_CALL CreateSampler( VkDevice, const VkSamplerCreateInfo* info, const VkAllocationCallbacks*, VkSampler* out ) {
	const auto address = []( VkSamplerAddressMode mode ) {
		return mode == VK_SAMPLER_ADDRESS_MODE_REPEAT ? WGPUAddressMode_Repeat :
			mode == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT ? WGPUAddressMode_MirrorRepeat : WGPUAddressMode_ClampToEdge;
	};
	const auto filter = []( VkFilter f ) { return f == VK_FILTER_LINEAR ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest; };
	WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
	descriptor.addressModeU = address( info->addressModeU );
	descriptor.addressModeV = address( info->addressModeV );
	descriptor.addressModeW = address( info->addressModeW );
	descriptor.magFilter = filter( info->magFilter );
	descriptor.minFilter = filter( info->minFilter );
	descriptor.mipmapFilter = info->mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
	descriptor.lodMinClamp = Max( info->minLod, 0.0f );
	descriptor.lodMaxClamp = idMath::ClampFloat( descriptor.lodMinClamp, 32.0f, info->maxLod );
	descriptor.maxAnisotropy = 1;
	if ( info->anisotropyEnable && info->maxAnisotropy > 1.0f && descriptor.magFilter == WGPUFilterMode_Linear &&
		descriptor.minFilter == WGPUFilterMode_Linear && descriptor.mipmapFilter == WGPUMipmapFilterMode_Linear ) {
		descriptor.maxAnisotropy = static_cast< uint16_t >( Min( info->maxAnisotropy, 16.0f ) );
	}
	vhSampler_t* sampler = new vhSampler_t;
	sampler->sampler = wgpuDeviceCreateSampler( device, &descriptor );
	*out = To< VkSampler >( sampler );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroySampler( VkDevice, VkSampler handle, const VkAllocationCallbacks* ) {
	vhSampler_t* sampler = From< vhSampler_t >( handle );
	if ( sampler != NULL ) {
		wgpuSamplerRelease( sampler->sampler );
		delete sampler;
	}
}

/*
===============================================================================

	Shaders, descriptors and pipelines

===============================================================================
*/

VkResult VKAPI_CALL CreateShaderModule( VkDevice, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks*, VkShaderModule* out ) {
	vhShader_t* shader = new vhShader_t;
	shader->words.assign( info->pCode, info->pCode + info->codeSize / 4 );
	Reflect( shader );
	WGPUShaderSourceSPIRV source = WGPU_SHADER_SOURCE_SPIRV_INIT;
	source.codeSize = static_cast< uint32_t >( shader->words.size() );
	source.code = shader->words.data();
	WGPUShaderModuleDescriptor descriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	descriptor.nextInChain = &source.chain;
	shader->module = wgpuDeviceCreateShaderModule( device, &descriptor );
	*out = To< VkShaderModule >( shader );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyShaderModule( VkDevice, VkShaderModule handle, const VkAllocationCallbacks* ) {
	vhShader_t* shader = From< vhShader_t >( handle );
	if ( shader != NULL ) {
		wgpuShaderModuleRelease( shader->module );	// pipelines hold their own reference
		delete shader;
	}
}

// layouts come from the shaders; these only have to be told apart from NULL
VkResult VKAPI_CALL CreateDescriptorSetLayout( VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*, VkDescriptorSetLayout* out ) {
	*out = To< VkDescriptorSetLayout >( &adapterName );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyDescriptorSetLayout( VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks* ) {
}

VkResult VKAPI_CALL CreatePipelineLayout( VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*, VkPipelineLayout* out ) {
	*out = To< VkPipelineLayout >( &adapterName );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyPipelineLayout( VkDevice, VkPipelineLayout, const VkAllocationCallbacks* ) {
}

VkResult VKAPI_CALL CreateDescriptorPool( VkDevice, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorPool* out ) {
	vhDescriptorPool_t* pool = new vhDescriptorPool_t;
	pool->maxSets = info->maxSets;
	*out = To< VkDescriptorPool >( pool );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyDescriptorPool( VkDevice, VkDescriptorPool handle, const VkAllocationCallbacks* ) {
	vhDescriptorPool_t* pool = From< vhDescriptorPool_t >( handle );
	if ( pool != NULL ) {
		for ( size_t i = 0; i < pool->sets.size(); i++ ) {
			pool->sets[ i ]->Drop();
			delete pool->sets[ i ];
		}
		delete pool;
	}
}

VkResult VKAPI_CALL AllocateDescriptorSets( VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out ) {
	vhDescriptorPool_t* pool = From< vhDescriptorPool_t >( info->descriptorPool );
	if ( pool->sets.size() + info->descriptorSetCount > pool->maxSets ) {
		return VK_ERROR_OUT_OF_POOL_MEMORY;
	}
	for ( uint32_t i = 0; i < info->descriptorSetCount; i++ ) {
		vhDescriptorSet_t* set = new vhDescriptorSet_t;
		memset( set->bindings, 0, sizeof( set->bindings ) );
		pool->sets.push_back( set );
		out[ i ] = To< VkDescriptorSet >( set );
	}
	return VK_SUCCESS;
}

VkResult VKAPI_CALL FreeDescriptorSets( VkDevice, VkDescriptorPool handle, uint32_t count, const VkDescriptorSet* handles ) {
	vhDescriptorPool_t* pool = From< vhDescriptorPool_t >( handle );
	for ( uint32_t i = 0; i < count; i++ ) {
		vhDescriptorSet_t* set = From< vhDescriptorSet_t >( handles[ i ] );
		for ( size_t j = 0; j < pool->sets.size(); j++ ) {
			if ( pool->sets[ j ] == set ) {
				pool->sets[ j ] = pool->sets.back();
				pool->sets.pop_back();
				set->Drop();
				delete set;
				break;
			}
		}
	}
	return VK_SUCCESS;
}

void VKAPI_CALL UpdateDescriptorSets( VkDevice, uint32_t count, const VkWriteDescriptorSet* writes, uint32_t, const VkCopyDescriptorSet* ) {
	for ( uint32_t i = 0; i < count; i++ ) {
		const VkWriteDescriptorSet& write = writes[ i ];
		vhDescriptorSet_t* set = From< vhDescriptorSet_t >( write.dstSet );
		set->Drop();
		for ( uint32_t j = 0; j < write.descriptorCount; j++ ) {
			if ( write.dstBinding + j >= MAX_BINDINGS ) {
				WarnOnce( "a descriptor binding out of range" );
				break;
			}
			vhDescriptorBinding_t& binding = set->bindings[ write.dstBinding + j ];
			if ( write.pImageInfo != NULL ) {
				binding.view = From< vhView_t >( write.pImageInfo[ j ].imageView );
				binding.sampler = From< vhSampler_t >( write.pImageInfo[ j ].sampler );
			} else if ( write.pBufferInfo != NULL ) {
				binding.buffer = From< vhBuffer_t >( write.pBufferInfo[ j ].buffer );
				binding.offset = write.pBufferInfo[ j ].offset;
				binding.range = write.pBufferInfo[ j ].range;
			}
		}
	}
}

VkResult VKAPI_CALL CreateGraphicsPipelines( VkDevice, VkPipelineCache, uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
	const VkAllocationCallbacks*, VkPipeline* out ) {
	VH_StillLoading();
	for ( uint32_t n = 0; n < count; n++ ) {
		const VkGraphicsPipelineCreateInfo& info = infos[ n ];
		vhPipeline_t* p = new vhPipeline_t();
		vhSetInfo_t sets[ MAX_SETS ];
		for ( uint32_t i = 0; i < info.stageCount; i++ ) {
			const VkPipelineShaderStageCreateInfo& stage = info.pStages[ i ];
			vhShader_t* shader = From< vhShader_t >( stage.module );
			const bool vertex = stage.stage == VK_SHADER_STAGE_VERTEX_BIT;
			( vertex ? p->vertex : p->fragment ) = shader->module;
			wgpuShaderModuleAddRef( shader->module );
			for ( int set = 0; set < MAX_SETS; set++ ) {
				for ( int slot = 0; slot < MAX_BINDINGS * 2; slot++ ) {
					const vhBindingInfo_t& from = shader->sets[ set ].bindings[ slot ];
					if ( from.kind != vhBindingInfo_t::NONE ) {
						const WGPUShaderStage stages = sets[ set ].bindings[ slot ].stages | from.stages;
						sets[ set ].bindings[ slot ] = from;
						sets[ set ].bindings[ slot ].stages = stages;
					}
				}
			}
			// the one constant the shaders have is a bool, constant_id 0
			const VkSpecializationInfo* special = stage.pSpecializationInfo;
			if ( !vertex && special != NULL && special->mapEntryCount == 1 ) {
				bool declared = false;
				for ( size_t at = 5; at < shader->words.size(); at += Max( 1u, shader->words[ at ] >> 16 ) ) {
					// OpDecorate <id> SpecId
					declared |= ( shader->words[ at ] & 0xffff ) == 71 && shader->words[ at + 2 ] == 1;
				}
				if ( declared ) {
					VkBool32 value = VK_FALSE;
					memcpy( &value, static_cast< const byte* >( special->pData ) + special->pMapEntries[ 0 ].offset, sizeof( value ) );
					p->hasConstant = true;
					p->constant = WGPU_CONSTANT_ENTRY_INIT;
					p->constant.key = { "0", 1 };
					p->constant.value = value ? 1.0 : 0.0;
				}
			}
		}
		WGPUBindGroupLayout layouts[ MAX_SETS ];
		for ( int set = 0; set < MAX_SETS; set++ ) {
			p->sets[ set ] = set == PUSH_SET ? PushLayout() : Layout( sets[ set ] );
			layouts[ set ] = p->sets[ set ]->layout;
		}
		WGPUPipelineLayoutDescriptor layoutDescriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
		layoutDescriptor.bindGroupLayoutCount = MAX_SETS;
		layoutDescriptor.bindGroupLayouts = layouts;
		p->layout = wgpuDeviceCreatePipelineLayout( device, &layoutDescriptor );

		const VkPipelineVertexInputStateCreateInfo* input = info.pVertexInputState;
		for ( uint32_t i = 0; input != NULL && i < input->vertexBindingDescriptionCount && i < 4; i++ ) {
			const VkVertexInputBindingDescription& binding = input->pVertexBindingDescriptions[ i ];
			p->buffers[ binding.binding ] = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
			p->buffers[ binding.binding ].stepMode = WGPUVertexStepMode_Vertex;
			p->buffers[ binding.binding ].arrayStride = binding.stride;
			p->strides[ binding.binding ] = binding.stride;
			p->numBuffers = Max< int >( p->numBuffers, binding.binding + 1 );
		}
		for ( uint32_t i = 0; input != NULL && i < input->vertexAttributeDescriptionCount; i++ ) {
			const VkVertexInputAttributeDescription& from = input->pVertexAttributeDescriptions[ i ];
			WGPUVertexAttribute attribute = WGPU_VERTEX_ATTRIBUTE_INIT;
			attribute.format = VertexFormat( from.format );
			attribute.offset = from.offset;
			attribute.shaderLocation = from.location;
			if ( attribute.format == 0 ) {
				WarnOnce( va( "vertex format %d is not known", from.format ) );
			}
			p->attributes[ from.binding ].push_back( attribute );
		}

		const VkPipelineRasterizationStateCreateInfo& raster = *info.pRasterizationState;
		p->primitive = WGPU_PRIMITIVE_STATE_INIT;
		p->fan = info.pInputAssemblyState->topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
		p->primitive.topology = info.pInputAssemblyState->topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST ?
			WGPUPrimitiveTopology_LineList : WGPUPrimitiveTopology_TriangleList;
		p->primitive.frontFace = raster.frontFace == VK_FRONT_FACE_CLOCKWISE ? WGPUFrontFace_CW : WGPUFrontFace_CCW;
		p->primitive.cullMode = raster.cullMode == VK_CULL_MODE_FRONT_BIT ? WGPUCullMode_Front :
			raster.cullMode == VK_CULL_MODE_BACK_BIT ? WGPUCullMode_Back : WGPUCullMode_None;
		p->depthBias = raster.depthBiasEnable == VK_TRUE;
		p->samples = info.pMultisampleState->rasterizationSamples;

		const VkPipelineRenderingCreateInfo* rendering = static_cast< const VkPipelineRenderingCreateInfo* >( info.pNext );
		const VkPipelineDepthStencilStateCreateInfo* depth = info.pDepthStencilState;
		p->hasDepthStencil = rendering->depthAttachmentFormat != VK_FORMAT_UNDEFINED;
		p->depthStencil = WGPU_DEPTH_STENCIL_STATE_INIT;
		p->depthStencil.format = Format( rendering->depthAttachmentFormat ).format;
		p->depthStencil.depthCompare = WGPUCompareFunction_Always;
		p->depthStencil.depthWriteEnabled = WGPUOptionalBool_False;
		if ( depth != NULL && p->hasDepthStencil ) {
			if ( depth->depthTestEnable ) {
				p->depthStencil.depthCompare = Compare( depth->depthCompareOp );
				p->depthStencil.depthWriteEnabled = depth->depthWriteEnable ? WGPUOptionalBool_True : WGPUOptionalBool_False;
			}
			if ( depth->stencilTestEnable ) {
				const auto face = []( const VkStencilOpState& from, WGPUStencilFaceState& to ) {
					to.compare = Compare( from.compareOp );
					to.failOp = StencilOp( from.failOp );
					to.depthFailOp = StencilOp( from.depthFailOp );
					to.passOp = StencilOp( from.passOp );
				};
				face( depth->front, p->depthStencil.stencilFront );
				face( depth->back, p->depthStencil.stencilBack );
				p->depthStencil.stencilReadMask = depth->front.compareMask;
				p->depthStencil.stencilWriteMask = depth->front.writeMask;
				p->stencilReference = depth->front.reference;
				p->hasStencil = true;
			}
		}
		if ( rendering->colorAttachmentCount > 0 ) {
			p->hasTarget = true;
			p->target = WGPU_COLOR_TARGET_STATE_INIT;
			p->target.format = Format( rendering->pColorAttachmentFormats[ 0 ] ).format;
			const VkPipelineColorBlendAttachmentState& blend = info.pColorBlendState->pAttachments[ 0 ];
			p->target.writeMask = blend.colorWriteMask;	// the bits are the same
			if ( blend.blendEnable ) {
				p->hasBlend = true;
				p->blend.color.operation = BlendOp( blend.colorBlendOp );
				p->blend.color.srcFactor = Factor( blend.srcColorBlendFactor );
				p->blend.color.dstFactor = Factor( blend.dstColorBlendFactor );
				p->blend.alpha.operation = BlendOp( blend.alphaBlendOp );
				p->blend.alpha.srcFactor = Factor( blend.srcAlphaBlendFactor );
				p->blend.alpha.dstFactor = Factor( blend.dstAlphaBlendFactor );
			}
		}
		out[ n ] = To< VkPipeline >( p );
	}
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyPipeline( VkDevice, VkPipeline handle, const VkAllocationCallbacks* ) {
	vhPipeline_t* p = From< vhPipeline_t >( handle );
	if ( p == NULL ) {
		return;
	}
	for ( size_t i = 0; i < p->variants.size(); i++ ) {
		wgpuRenderPipelineRelease( p->variants[ i ].pipeline );
	}
	wgpuShaderModuleRelease( p->vertex );
	wgpuShaderModuleRelease( p->fragment );
	wgpuPipelineLayoutRelease( p->layout );
	delete p;
}

/*
===============================================================================

	Command buffers

===============================================================================
*/

VkResult VKAPI_CALL CreateCommandPool( VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* out ) {
	*out = To< VkCommandPool >( new vhCommandPool_t );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyCommandPool( VkDevice, VkCommandPool handle, const VkAllocationCallbacks* ) {
	vhCommandPool_t* pool = From< vhCommandPool_t >( handle );
	if ( pool == NULL ) {
		return;
	}
	for ( size_t i = 0; i < pool->buffers.size(); i++ ) {
		vhCommandBuffer_t* cmd = pool->buffers[ i ];
		ReleaseEncoder( cmd );
		for ( size_t j = 0; j < cmd->pushBlocks.size(); j++ ) {
			wgpuBindGroupRelease( cmd->pushBlocks[ j ].group );
			wgpuBufferDestroy( cmd->pushBlocks[ j ].buffer );
			wgpuBufferRelease( cmd->pushBlocks[ j ].buffer );
		}
		delete cmd;
	}
	delete pool;
}

VkResult VKAPI_CALL ResetCommandPool( VkDevice, VkCommandPool, VkCommandPoolResetFlags ) {
	return VK_SUCCESS;	// vkBeginCommandBuffer resets each buffer
}

VkResult VKAPI_CALL AllocateCommandBuffers( VkDevice, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out ) {
	vhCommandPool_t* pool = From< vhCommandPool_t >( info->commandPool );
	for ( uint32_t i = 0; i < info->commandBufferCount; i++ ) {
		vhCommandBuffer_t* cmd = new vhCommandBuffer_t();
		pool->buffers.push_back( cmd );
		out[ i ] = To< VkCommandBuffer >( cmd );
	}
	return VK_SUCCESS;
}

VkResult VKAPI_CALL BeginCommandBuffer( VkCommandBuffer handle, const VkCommandBufferBeginInfo* ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	ReleaseEncoder( cmd );
	WGPUCommandEncoderDescriptor descriptor = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
	cmd->encoder = wgpuDeviceCreateCommandEncoder( device, &descriptor );
	cmd->pipeline = NULL;
	memset( cmd->sets, 0, sizeof( cmd->sets ) );
	memset( cmd->dynamicOffsets, 0, sizeof( cmd->dynamicOffsets ) );
	memset( cmd->vertexBuffers, 0, sizeof( cmd->vertexBuffers ) );
	memset( cmd->push, 0, sizeof( cmd->push ) );
	cmd->indexBuffer = NULL;
	cmd->biasConstant = cmd->biasClamp = cmd->biasSlope = 0.0f;
	cmd->pushData.clear();
	cmd->ranges.clear();
	ForgetPassState( cmd );
	return VK_SUCCESS;
}

VkResult VKAPI_CALL EndCommandBuffer( VkCommandBuffer ) {
	return VK_SUCCESS;
}

VkResult Submit( vhCommandBuffer_t* cmd ) {
	if ( cmd->encoder == NULL ) {
		return VK_SUCCESS;
	}
	for ( size_t i = 0; i < cmd->ranges.size(); i++ ) {
		const vhRange_t& range = cmd->ranges[ i ];
		WriteFromHost( range.buffer, range.low, range.buffer->Host() + range.low, range.high - range.low );
	}
	const size_t blockBytes = PUSH_BLOCK_DRAWS * PUSH_BYTES;
	for ( size_t at = 0, block = 0; at < cmd->pushData.size(); at += blockBytes, block++ ) {
		wgpuQueueWriteBuffer( queue, cmd->pushBlocks[ block ].buffer, 0, &cmd->pushData[ at ],
			Min( blockBytes, cmd->pushData.size() - at ) );
	}
	const WGPUCommandBuffer commands = wgpuCommandEncoderFinish( cmd->encoder, NULL );
	wgpuQueueSubmit( queue, 1, &commands );
	wgpuCommandBufferRelease( commands );
	ReleaseEncoder( cmd );
	return VK_SUCCESS;
}

// WebGPU refuses a wrong call without a word to the caller; say so, a few times at most
void ReportErrors( void ) {
	static int reported = 0;
	char message[ 1024 ];
	size_t length = 0;
	while ( vh_gpu_take_uncaptured( device, message, sizeof( message ) - 1, &length ) != 0 ) {
		message[ Min( length, sizeof( message ) - 1 ) ] = '\0';
		if ( ++reported <= 20 ) {
			common->Printf( "WebGPU error: %s\n", message );
		}
	}
}

VkResult VKAPI_CALL QueueSubmit2( VkQueue, uint32_t count, const VkSubmitInfo2* submits, VkFence ) {
	for ( uint32_t i = 0; i < count; i++ ) {
		for ( uint32_t j = 0; j < submits[ i ].commandBufferInfoCount; j++ ) {
			Submit( From< vhCommandBuffer_t >( submits[ i ].pCommandBufferInfos[ j ].commandBuffer ) );
		}
	}
	ReportErrors();
	return VK_SUCCESS;
}

VkResult VKAPI_CALL CreateSemaphore( VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* out ) {
	*out = To< VkSemaphore >( &adapterName );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroySemaphore( VkDevice, VkSemaphore, const VkAllocationCallbacks* ) {
}

VkResult VKAPI_CALL CreateFence( VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* out ) {
	*out = To< VkFence >( &adapterName );
	return VK_SUCCESS;
}

void VKAPI_CALL DestroyFence( VkDevice, VkFence, const VkAllocationCallbacks* ) {
}

VkResult VKAPI_CALL WaitForFences( VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t ) {
	return VK_SUCCESS;
}

VkResult VKAPI_CALL ResetFences( VkDevice, uint32_t, const VkFence* ) {
	return VK_SUCCESS;
}

/*
===============================================================================

	Commands

===============================================================================
*/

void VKAPI_CALL CmdPipelineBarrier2( VkCommandBuffer, const VkDependencyInfo* ) {
}

void VKAPI_CALL CmdCopyBuffer( VkCommandBuffer handle, VkBuffer source, VkBuffer target, uint32_t count, const VkBufferCopy* regions ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	vhBuffer_t* from = From< vhBuffer_t >( source );
	vhBuffer_t* to = From< vhBuffer_t >( target );
	for ( uint32_t i = 0; i < count; i++ ) {
		if ( from->Host() != NULL ) {
			WriteFromHost( to, regions[ i ].dstOffset, from->Host() + regions[ i ].srcOffset, regions[ i ].size );
		} else {
			wgpuCommandEncoderCopyBufferToBuffer( cmd->encoder, GpuBuffer( from ), regions[ i ].srcOffset, GpuBuffer( to ),
				regions[ i ].dstOffset, ( regions[ i ].size + 3 ) & ~3ull );
		}
	}
}

void VKAPI_CALL CmdCopyBufferToImage( VkCommandBuffer, VkBuffer source, VkImage target, VkImageLayout, uint32_t count, const VkBufferImageCopy* regions ) {
	const vhBuffer_t* from = From< vhBuffer_t >( source );
	const vhImage_t* to = From< vhImage_t >( target );
	if ( from->Host() == NULL ) {
		WarnOnce( "an image upload from device memory was dropped" );
		return;
	}
	const vhFormat_t format = FormatOf( to->format );
	for ( uint32_t i = 0; i < count; i++ ) {
		const VkBufferImageCopy& region = regions[ i ];
		const uint32_t rowTexels = region.bufferRowLength != 0 ? region.bufferRowLength : region.imageExtent.width;
		const uint32_t columns = ( region.imageExtent.width + format.blockSize - 1 ) / format.blockSize;
		const uint32_t rows = ( region.imageExtent.height + format.blockSize - 1 ) / format.blockSize;
		WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
		layout.bytesPerRow = ( rowTexels + format.blockSize - 1 ) / format.blockSize * format.blockBytes;
		layout.rowsPerImage = region.bufferImageHeight != 0 ?
			( region.bufferImageHeight + format.blockSize - 1 ) / format.blockSize : rows;
		const uint32_t layers = Max( region.imageSubresource.layerCount, 1u );
		WGPUTexelCopyTextureInfo info = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		info.texture = to->texture;
		info.mipLevel = region.imageSubresource.mipLevel;
		info.origin = { static_cast< uint32_t >( region.imageOffset.x ), static_cast< uint32_t >( region.imageOffset.y ),
			region.imageSubresource.baseArrayLayer };
		// block formats copy whole blocks, also at the edge of a small mip level
		const WGPUExtent3D extent = { columns * format.blockSize, rows * format.blockSize, layers };
		const size_t bytes = static_cast< size_t >( layout.bytesPerRow ) * ( static_cast< size_t >( layout.rowsPerImage ) * ( layers - 1 ) + rows - 1 ) +
			columns * format.blockBytes;
		wgpuQueueWriteTexture( queue, &info, from->Host() + region.bufferOffset, bytes, &layout, &extent );
	}
}

void VKAPI_CALL CmdCopyImage( VkCommandBuffer handle, VkImage source, VkImageLayout, VkImage target, VkImageLayout, uint32_t count, const VkImageCopy* regions ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	for ( uint32_t i = 0; i < count; i++ ) {
		const VkImageCopy& region = regions[ i ];
		WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT, to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		from.texture = From< vhImage_t >( source )->texture;
		from.mipLevel = region.srcSubresource.mipLevel;
		from.origin = { static_cast< uint32_t >( region.srcOffset.x ), static_cast< uint32_t >( region.srcOffset.y ), region.srcSubresource.baseArrayLayer };
		to.texture = From< vhImage_t >( target )->texture;
		to.mipLevel = region.dstSubresource.mipLevel;
		to.origin = { static_cast< uint32_t >( region.dstOffset.x ), static_cast< uint32_t >( region.dstOffset.y ), region.dstSubresource.baseArrayLayer };
		const WGPUExtent3D extent = { region.extent.width, region.extent.height, Max( region.srcSubresource.layerCount, 1u ) };
		wgpuCommandEncoderCopyTextureToTexture( cmd->encoder, &from, &to, &extent );
	}
}

// from one whole mip level to another: how the renderer makes mip chains
void VKAPI_CALL CmdBlitImage( VkCommandBuffer handle, VkImage source, VkImageLayout, VkImage target, VkImageLayout, uint32_t count,
	const VkImageBlit* regions, VkFilter filter ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	for ( uint32_t i = 0; i < count; i++ ) {
		for ( uint32_t layer = 0; layer < Max( regions[ i ].srcSubresource.layerCount, 1u ); layer++ ) {
			WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
			descriptor.dimension = WGPUTextureViewDimension_2D;
			descriptor.mipLevelCount = descriptor.arrayLayerCount = 1;
			descriptor.baseMipLevel = regions[ i ].srcSubresource.mipLevel;
			descriptor.baseArrayLayer = regions[ i ].srcSubresource.baseArrayLayer + layer;
			const WGPUTextureView from = wgpuTextureCreateView( From< vhImage_t >( source )->texture, &descriptor );
			descriptor.baseMipLevel = regions[ i ].dstSubresource.mipLevel;
			descriptor.baseArrayLayer = regions[ i ].dstSubresource.baseArrayLayer + layer;
			const WGPUTextureView to = wgpuTextureCreateView( From< vhImage_t >( target )->texture, &descriptor );
			Blit( cmd->encoder, from, to, From< vhImage_t >( target )->format, filter == VK_FILTER_LINEAR );
			wgpuTextureViewRelease( from );
			wgpuTextureViewRelease( to );
		}
	}
}

void VKAPI_CALL CmdBeginRendering( VkCommandBuffer handle, const VkRenderingInfo* info ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	const auto load = []( VkAttachmentLoadOp op ) { return op == VK_ATTACHMENT_LOAD_OP_LOAD ? WGPULoadOp_Load : WGPULoadOp_Clear; };
	const auto store = []( VkAttachmentStoreOp op ) { return op == VK_ATTACHMENT_STORE_OP_STORE ? WGPUStoreOp_Store : WGPUStoreOp_Discard; };
	WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
	cmd->colorFormat = cmd->depthFormat = WGPUTextureFormat_Undefined;
	cmd->passSamples = 1;
	cmd->passWidth = info->renderArea.extent.width;
	cmd->passHeight = info->renderArea.extent.height;
	if ( info->colorAttachmentCount > 0 ) {
		const VkRenderingAttachmentInfo& from = info->pColorAttachments[ 0 ];
		const vhView_t* view = From< vhView_t >( from.imageView );
		color.view = view->view;
		color.resolveTarget = from.resolveMode != VK_RESOLVE_MODE_NONE ? From< vhView_t >( from.resolveImageView )->view : NULL;
		color.loadOp = load( from.loadOp );
		color.storeOp = store( from.storeOp );
		color.clearValue = { from.clearValue.color.float32[ 0 ], from.clearValue.color.float32[ 1 ],
			from.clearValue.color.float32[ 2 ], from.clearValue.color.float32[ 3 ] };
		descriptor.colorAttachmentCount = 1;
		descriptor.colorAttachments = &color;
		cmd->colorFormat = view->image->format;
		cmd->passSamples = view->image->samples;
	}
	WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
	if ( info->pDepthAttachment != NULL && info->pDepthAttachment->imageView != VK_NULL_HANDLE ) {
		const vhView_t* view = From< vhView_t >( info->pDepthAttachment->imageView );
		depth.view = view->view;
		depth.depthLoadOp = load( info->pDepthAttachment->loadOp );
		depth.depthStoreOp = store( info->pDepthAttachment->storeOp );
		depth.depthClearValue = info->pDepthAttachment->clearValue.depthStencil.depth;
		const VkRenderingAttachmentInfo* stencil = info->pStencilAttachment;
		// the format has a stencil whether or not this pass names it
		depth.stencilLoadOp = stencil != NULL ? load( stencil->loadOp ) : WGPULoadOp_Clear;
		// the renderer stops and restarts its main pass (CopyCurrentRender), and loads what it
		// said it did not need stored; keep it
		depth.stencilStoreOp = WGPUStoreOp_Store;
		depth.stencilClearValue = stencil != NULL ? stencil->clearValue.depthStencil.stencil : 0;
		descriptor.depthStencilAttachment = &depth;
		cmd->depthFormat = view->image->format;
	}
	cmd->pass = wgpuCommandEncoderBeginRenderPass( cmd->encoder, &descriptor );
	ForgetPassState( cmd );
}

void VKAPI_CALL CmdEndRendering( VkCommandBuffer handle ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	if ( cmd->pass != NULL ) {
		wgpuRenderPassEncoderEnd( cmd->pass );
		wgpuRenderPassEncoderRelease( cmd->pass );
		cmd->pass = NULL;
	}
}

void VKAPI_CALL CmdSetViewport( VkCommandBuffer handle, uint32_t, uint32_t, const VkViewport* viewport ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	if ( memcmp( &cmd->viewport, viewport, sizeof( *viewport ) ) != 0 ) {
		cmd->viewport = *viewport;
		cmd->viewportDirty = true;
	}
}

void VKAPI_CALL CmdSetScissor( VkCommandBuffer handle, uint32_t, uint32_t, const VkRect2D* scissor ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	if ( memcmp( &cmd->scissor, scissor, sizeof( *scissor ) ) != 0 ) {
		cmd->scissor = *scissor;
		cmd->scissorDirty = true;
	}
}

void VKAPI_CALL CmdSetDepthBias( VkCommandBuffer handle, float constant, float clamp, float slope ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	cmd->biasConstant = constant;
	cmd->biasClamp = clamp;
	cmd->biasSlope = slope;
}

void VKAPI_CALL CmdClearAttachments( VkCommandBuffer handle, uint32_t count, const VkClearAttachment* attachments, uint32_t rectCount, const VkClearRect* rects ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	if ( cmd->pass == NULL ) {
		return;
	}
	for ( uint32_t i = 0; i < count; i++ ) {
		const VkClearAttachment& clear = attachments[ i ];
		float constants[ 8 ];
		memcpy( constants, clear.clearValue.color.float32, sizeof( float ) * 4 );
		constants[ 4 ] = ( clear.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT ) != 0 ? 0.0f : clear.clearValue.depthStencil.depth;
		constants[ 5 ] = constants[ 6 ] = constants[ 7 ] = 0.0f;
		uint32_t offset = 0;
		const WGPUBindGroup group = PushSlot( cmd, constants, sizeof( constants ), offset );
		wgpuRenderPassEncoderSetPipeline( cmd->pass, ClearPipeline( cmd->colorFormat, cmd->depthFormat, cmd->passSamples, clear.aspectMask ) );
		wgpuRenderPassEncoderSetBindGroup( cmd->pass, 0, group, 1, &offset );
		if ( ( clear.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT ) != 0 ) {
			wgpuRenderPassEncoderSetStencilReference( cmd->pass, clear.clearValue.depthStencil.stencil );
		}
		wgpuRenderPassEncoderSetViewport( cmd->pass, 0.0f, 0.0f, cmd->passWidth, cmd->passHeight, 0.0f, 1.0f );
		for ( uint32_t j = 0; j < rectCount; j++ ) {
			const VkRect2D& rect = rects[ j ].rect;
			const int x0 = Max( rect.offset.x, 0 ), y0 = Max( rect.offset.y, 0 );
			const int x1 = Min< int >( rect.offset.x + rect.extent.width, cmd->passWidth );
			const int y1 = Min< int >( rect.offset.y + rect.extent.height, cmd->passHeight );
			if ( x1 > x0 && y1 > y0 ) {
				wgpuRenderPassEncoderSetScissorRect( cmd->pass, x0, y0, x1 - x0, y1 - y0 );
				wgpuRenderPassEncoderDraw( cmd->pass, 3, 1, 0, 0 );
			}
		}
	}
	ForgetPassState( cmd );
}

void VKAPI_CALL CmdBindPipeline( VkCommandBuffer handle, VkPipelineBindPoint, VkPipeline pipeline ) {
	From< vhCommandBuffer_t >( handle )->pipeline = From< vhPipeline_t >( pipeline );
}

void VKAPI_CALL CmdBindDescriptorSets( VkCommandBuffer handle, VkPipelineBindPoint, VkPipelineLayout, uint32_t first, uint32_t count,
	const VkDescriptorSet* sets, uint32_t offsetCount, const uint32_t* offsets ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	for ( uint32_t i = 0; i < count && first + i < static_cast< uint32_t >( PUSH_SET ); i++ ) {
		cmd->sets[ first + i ] = From< vhDescriptorSet_t >( sets[ i ] );
		// only the joint palette (set 1) has a dynamic offset
		cmd->dynamicOffsets[ first + i ] = offsetCount > 0 && i == count - 1 ? offsets[ 0 ] : 0;
	}
}

void VKAPI_CALL CmdPushConstants( VkCommandBuffer handle, VkPipelineLayout, VkShaderStageFlags, uint32_t offset, uint32_t bytes, const void* data ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	if ( PUSH_CONSTANTS_AT + offset + bytes > PUSH_BYTES ) {
		WarnOnce( "push constants out of range" );
		return;
	}
	memcpy( cmd->push + PUSH_CONSTANTS_AT + offset, data, bytes );
	cmd->pushDirty = true;
}

void VKAPI_CALL CmdBindVertexBuffers( VkCommandBuffer handle, uint32_t first, uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	for ( uint32_t i = 0; i < count && first + i < 4; i++ ) {
		vhBuffer_t* buffer = From< vhBuffer_t >( buffers[ i ] );
		if ( cmd->vertexBuffers[ first + i ] != buffer || cmd->vertexOffsets[ first + i ] != offsets[ i ] ) {
			cmd->vertexBuffers[ first + i ] = buffer;
			cmd->vertexOffsets[ first + i ] = offsets[ i ];
			cmd->vertexDirty = true;
		}
	}
}

void VKAPI_CALL CmdBindIndexBuffer( VkCommandBuffer handle, VkBuffer buffer, VkDeviceSize offset, VkIndexType type ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	cmd->indexBuffer = From< vhBuffer_t >( buffer );
	cmd->indexOffset = offset;
	cmd->index32 = type == VK_INDEX_TYPE_UINT32;
	cmd->indexDirty = true;
}

void VKAPI_CALL CmdDraw( VkCommandBuffer handle, uint32_t vertices, uint32_t instances, uint32_t first, uint32_t firstInstance ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	if ( vertices == 0 || !PrepareDraw( cmd ) ) {
		return;
	}
	NoteVertices( cmd, first, vertices );
	if ( !cmd->pipeline->fan ) {
		wgpuRenderPassEncoderDraw( cmd->pass, vertices, instances, first, firstInstance );
		return;
	}
	// a fan: triangles 0 1 2, 0 2 3, ... through one shared index buffer
	const uint32_t MAX_FAN = 16384;
	static WGPUBuffer fan = NULL;
	if ( fan == NULL ) {
		std::vector< uint16_t > indexes;
		for ( uint32_t i = 2; i < MAX_FAN; i++ ) {
			indexes.push_back( 0 );
			indexes.push_back( static_cast< uint16_t >( i - 1 ) );
			indexes.push_back( static_cast< uint16_t >( i ) );
		}
		fan = NewBuffer( indexes.size() * 2, WGPUBufferUsage_Index );
		wgpuQueueWriteBuffer( queue, fan, 0, indexes.data(), indexes.size() * 2 );
	}
	if ( vertices < 3 || vertices > MAX_FAN ) {
		return;
	}
	wgpuRenderPassEncoderSetIndexBuffer( cmd->pass, fan, WGPUIndexFormat_Uint16, 0, WGPU_WHOLE_SIZE );
	cmd->indexDirty = true;
	wgpuRenderPassEncoderDrawIndexed( cmd->pass, ( vertices - 2 ) * 3, instances, 0, first, firstInstance );
}

void VKAPI_CALL CmdDrawIndexed( VkCommandBuffer handle, uint32_t indexes, uint32_t instances, uint32_t first, int32_t vertexOffset, uint32_t firstInstance ) {
	vhCommandBuffer_t* cmd = From< vhCommandBuffer_t >( handle );
	vhBuffer_t* buffer = cmd->indexBuffer;
	if ( indexes == 0 || buffer == NULL || !PrepareDraw( cmd ) ) {
		return;
	}
	const uint32_t indexBytes = cmd->index32 ? 4 : 2;
	const byte* host = buffer->Host();
	if ( host != NULL ) {
		const VkDeviceSize start = cmd->indexOffset + static_cast< VkDeviceSize >( first ) * indexBytes;
		NoteRead( cmd, buffer, start, start + static_cast< VkDeviceSize >( indexes ) * indexBytes );
	}
	bool hostVertices = false;
	for ( int i = 0; i < cmd->pipeline->numBuffers; i++ ) {
		hostVertices |= cmd->vertexBuffers[ i ]->Host() != NULL;
	}
	if ( hostVertices ) {
		if ( host == NULL ) {
			NoteVertices( cmd, 0, ( cmd->vertexBuffers[ 0 ]->size - cmd->vertexOffsets[ 0 ] ) / cmd->pipeline->strides[ 0 ] );
		} else {
			uint32_t low = UINT32_MAX, high = 0;
			const byte* data = host + cmd->indexOffset;
			for ( uint32_t i = first; i < first + indexes; i++ ) {
				const uint32_t index = cmd->index32 ? reinterpret_cast< const uint32_t* >( data )[ i ] : reinterpret_cast< const uint16_t* >( data )[ i ];
				low = Min( low, index );
				high = Max( high, index );
			}
			NoteVertices( cmd, static_cast< int64_t >( vertexOffset ) + low, static_cast< int64_t >( high ) - low + 1 );
		}
	}
	if ( cmd->indexDirty ) {
		cmd->indexDirty = false;
		wgpuRenderPassEncoderSetIndexBuffer( cmd->pass, GpuBuffer( buffer ), cmd->index32 ? WGPUIndexFormat_Uint32 : WGPUIndexFormat_Uint16,
			cmd->indexOffset, WGPU_WHOLE_SIZE );
	}
	wgpuRenderPassEncoderDrawIndexed( cmd->pass, indexes, instances, first, vertexOffset, firstInstance );
}

/*
===============================================================================

	The loader

===============================================================================
*/

// only r_vkScreenshot, a developer's tool, uses this; WebGPU's copy could not be read back here
// (no mapping), so its picture is black. valhalla run --screenshot takes one instead.
void VKAPI_CALL CmdCopyImageToBuffer( VkCommandBuffer, VkImage, VkImageLayout, VkBuffer, uint32_t, const VkBufferImageCopy* ) {
}

PFN_vkVoidFunction VKAPI_CALL GetProcAddr( const char* name );

PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr( VkInstance, const char* name ) {
	return GetProcAddr( name );
}

PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr( VkDevice, const char* name ) {
	return GetProcAddr( name );
}

template< typename T > PFN_vkVoidFunction Function( T function ) {
	return reinterpret_cast< PFN_vkVoidFunction >( function );
}

PFN_vkVoidFunction VKAPI_CALL GetProcAddr( const char* name ) {
	// each is checked against Vulkan's own type: a call through a pointer of another type traps
#define VH_FUNCTION( vulkan, ours ) { #vulkan, Function< PFN_##vulkan >( ours ) }
	static const struct {
		const char*			name;
		PFN_vkVoidFunction	function;
	} functions[] = {
		VH_FUNCTION( vkGetInstanceProcAddr, GetInstanceProcAddr ),
		VH_FUNCTION( vkGetDeviceProcAddr, GetDeviceProcAddr ),
		VH_FUNCTION( vkEnumerateInstanceVersion, EnumerateInstanceVersion ),
		VH_FUNCTION( vkEnumerateInstanceExtensionProperties, EnumerateInstanceExtensionProperties ),
		VH_FUNCTION( vkEnumerateInstanceLayerProperties, EnumerateInstanceLayerProperties ),
		VH_FUNCTION( vkCreateInstance, CreateInstance ),
		VH_FUNCTION( vkDestroyInstance, DestroyInstance ),
		VH_FUNCTION( vkDestroySurfaceKHR, DestroySurface ),
		VH_FUNCTION( vkEnumeratePhysicalDevices, EnumeratePhysicalDevices ),
		VH_FUNCTION( vkGetPhysicalDeviceProperties, GetPhysicalDeviceProperties ),
		VH_FUNCTION( vkGetPhysicalDeviceProperties2, GetPhysicalDeviceProperties2 ),
		VH_FUNCTION( vkGetPhysicalDeviceFormatProperties, GetPhysicalDeviceFormatProperties ),
		VH_FUNCTION( vkGetPhysicalDeviceMemoryProperties, GetPhysicalDeviceMemoryProperties ),
		VH_FUNCTION( vkGetPhysicalDeviceFeatures2, GetPhysicalDeviceFeatures2 ),
		VH_FUNCTION( vkGetPhysicalDeviceQueueFamilyProperties, GetPhysicalDeviceQueueFamilyProperties ),
		VH_FUNCTION( vkEnumerateDeviceExtensionProperties, EnumerateDeviceExtensionProperties ),
		VH_FUNCTION( vkGetPhysicalDeviceSurfaceSupportKHR, GetPhysicalDeviceSurfaceSupport ),
		VH_FUNCTION( vkGetPhysicalDeviceSurfaceCapabilitiesKHR, GetPhysicalDeviceSurfaceCapabilities ),
		VH_FUNCTION( vkGetPhysicalDeviceSurfaceFormatsKHR, GetPhysicalDeviceSurfaceFormats ),
		VH_FUNCTION( vkGetPhysicalDeviceSurfacePresentModesKHR, GetPhysicalDeviceSurfacePresentModes ),
		VH_FUNCTION( vkCreateDevice, CreateDevice ),
		VH_FUNCTION( vkDestroyDevice, DestroyDevice ),
		VH_FUNCTION( vkGetDeviceQueue, GetDeviceQueue ),
		VH_FUNCTION( vkDeviceWaitIdle, DeviceWaitIdle ),
		VH_FUNCTION( vkQueueWaitIdle, QueueWaitIdle ),
		VH_FUNCTION( vkCreateSwapchainKHR, CreateSwapchain ),
		VH_FUNCTION( vkDestroySwapchainKHR, DestroySwapchain ),
		VH_FUNCTION( vkGetSwapchainImagesKHR, GetSwapchainImages ),
		VH_FUNCTION( vkAcquireNextImageKHR, AcquireNextImage ),
		VH_FUNCTION( vkQueuePresentKHR, QueuePresent ),
		VH_FUNCTION( vkCreateImage, CreateImage ),
		VH_FUNCTION( vkDestroyImage, DestroyImage ),
		VH_FUNCTION( vkCreateImageView, CreateImageView ),
		VH_FUNCTION( vkDestroyImageView, DestroyImageView ),
		VH_FUNCTION( vkGetImageMemoryRequirements, GetImageMemoryRequirements ),
		VH_FUNCTION( vkAllocateMemory, AllocateMemory ),
		VH_FUNCTION( vkFreeMemory, FreeMemory ),
		VH_FUNCTION( vkBindImageMemory, BindImageMemory ),
		VH_FUNCTION( vkMapMemory, MapMemory ),
		VH_FUNCTION( vkUnmapMemory, UnmapMemory ),
		VH_FUNCTION( vkCreateBuffer, CreateBuffer ),
		VH_FUNCTION( vkDestroyBuffer, DestroyBuffer ),
		VH_FUNCTION( vkGetBufferMemoryRequirements, GetBufferMemoryRequirements ),
		VH_FUNCTION( vkBindBufferMemory, BindBufferMemory ),
		VH_FUNCTION( vkCreateSampler, CreateSampler ),
		VH_FUNCTION( vkDestroySampler, DestroySampler ),
		VH_FUNCTION( vkCreateShaderModule, CreateShaderModule ),
		VH_FUNCTION( vkDestroyShaderModule, DestroyShaderModule ),
		VH_FUNCTION( vkCreateDescriptorSetLayout, CreateDescriptorSetLayout ),
		VH_FUNCTION( vkDestroyDescriptorSetLayout, DestroyDescriptorSetLayout ),
		VH_FUNCTION( vkCreateDescriptorPool, CreateDescriptorPool ),
		VH_FUNCTION( vkDestroyDescriptorPool, DestroyDescriptorPool ),
		VH_FUNCTION( vkAllocateDescriptorSets, AllocateDescriptorSets ),
		VH_FUNCTION( vkFreeDescriptorSets, FreeDescriptorSets ),
		VH_FUNCTION( vkUpdateDescriptorSets, UpdateDescriptorSets ),
		VH_FUNCTION( vkCreatePipelineLayout, CreatePipelineLayout ),
		VH_FUNCTION( vkDestroyPipelineLayout, DestroyPipelineLayout ),
		VH_FUNCTION( vkCreateGraphicsPipelines, CreateGraphicsPipelines ),
		VH_FUNCTION( vkDestroyPipeline, DestroyPipeline ),
		VH_FUNCTION( vkCreateCommandPool, CreateCommandPool ),
		VH_FUNCTION( vkDestroyCommandPool, DestroyCommandPool ),
		VH_FUNCTION( vkResetCommandPool, ResetCommandPool ),
		VH_FUNCTION( vkAllocateCommandBuffers, AllocateCommandBuffers ),
		VH_FUNCTION( vkBeginCommandBuffer, BeginCommandBuffer ),
		VH_FUNCTION( vkEndCommandBuffer, EndCommandBuffer ),
		VH_FUNCTION( vkQueueSubmit2, QueueSubmit2 ),
		VH_FUNCTION( vkCreateSemaphore, CreateSemaphore ),
		VH_FUNCTION( vkDestroySemaphore, DestroySemaphore ),
		VH_FUNCTION( vkCreateFence, CreateFence ),
		VH_FUNCTION( vkDestroyFence, DestroyFence ),
		VH_FUNCTION( vkWaitForFences, WaitForFences ),
		VH_FUNCTION( vkResetFences, ResetFences ),
		VH_FUNCTION( vkCmdPipelineBarrier2, CmdPipelineBarrier2 ),
		VH_FUNCTION( vkCmdCopyBuffer, CmdCopyBuffer ),
		VH_FUNCTION( vkCmdCopyBufferToImage, CmdCopyBufferToImage ),
		VH_FUNCTION( vkCmdCopyImage, CmdCopyImage ),
		VH_FUNCTION( vkCmdCopyImageToBuffer, CmdCopyImageToBuffer ),
		VH_FUNCTION( vkCmdBlitImage, CmdBlitImage ),
		VH_FUNCTION( vkCmdBeginRendering, CmdBeginRendering ),
		VH_FUNCTION( vkCmdEndRendering, CmdEndRendering ),
		VH_FUNCTION( vkCmdSetViewport, CmdSetViewport ),
		VH_FUNCTION( vkCmdSetScissor, CmdSetScissor ),
		VH_FUNCTION( vkCmdSetDepthBias, CmdSetDepthBias ),
		VH_FUNCTION( vkCmdClearAttachments, CmdClearAttachments ),
		VH_FUNCTION( vkCmdBindPipeline, CmdBindPipeline ),
		VH_FUNCTION( vkCmdBindDescriptorSets, CmdBindDescriptorSets ),
		VH_FUNCTION( vkCmdPushConstants, CmdPushConstants ),
		VH_FUNCTION( vkCmdBindVertexBuffers, CmdBindVertexBuffers ),
		VH_FUNCTION( vkCmdBindIndexBuffer, CmdBindIndexBuffer ),
		VH_FUNCTION( vkCmdDraw, CmdDraw ),
		VH_FUNCTION( vkCmdDrawIndexed, CmdDrawIndexed ),
	};
#undef VH_FUNCTION
	for ( size_t i = 0; i < sizeof( functions ) / sizeof( functions[ 0 ] ); i++ ) {
		if ( strcmp( functions[ i ].name, name ) == 0 ) {
			return functions[ i ].function;
		}
	}
	return NULL;
}

} // namespace

PFN_vkVoidFunction VH_GetVulkanLoader( void ) {
	return reinterpret_cast< PFN_vkVoidFunction >( GetInstanceProcAddr );
}
