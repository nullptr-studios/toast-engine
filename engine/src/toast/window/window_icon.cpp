#include "window_icon.hpp"

#ifdef TOAST_WINDOW_ICON
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>
#include <toast/log.hpp>
#endif

namespace toast {

#ifdef TOAST_WINDOW_ICON

static constexpr unsigned char k_icon[] = {
#include "player_256.png.h"
};

void setWindowIcon(SDL_Window* window) {
	SDL_Surface* icon = SDL_LoadPNG_IO(SDL_IOFromConstMem(k_icon, sizeof(k_icon)), true);
	if (icon == nullptr || !SDL_SetWindowIcon(window, icon)) {
		TOAST_WARN("SDLWindow", "Window icon failed: {}", SDL_GetError());
	}
	SDL_DestroySurface(icon);
}

#else

void setWindowIcon(SDL_Window* /*window*/) { }

#endif

}
