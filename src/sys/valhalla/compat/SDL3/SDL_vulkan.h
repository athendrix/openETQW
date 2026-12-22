// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef __VALHALLA_SDL_VULKAN_H__
#define __VALHALLA_SDL_VULKAN_H__

// see SDL.h beside this file
#include "SDL.h"
#include <vulkan/vulkan.h>

typedef void ( *SDL_FunctionPointer )( void );

bool				SDL_Vulkan_LoadLibrary( const char* path );
void				SDL_Vulkan_UnloadLibrary( void );
SDL_FunctionPointer	SDL_Vulkan_GetVkGetInstanceProcAddr( void );
char const* const*	SDL_Vulkan_GetInstanceExtensions( Uint32* count );
bool				SDL_Vulkan_CreateSurface( SDL_Window* window, VkInstance instance, const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface );

#endif /* !__VALHALLA_SDL_VULKAN_H__ */
