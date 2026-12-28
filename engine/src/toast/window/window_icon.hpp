#pragma once

#include <SDL3/SDL_video.h>

namespace toast {

/// Gives a window the player's icon on Linux; on Windows SDL takes it from the executable
void setWindowIcon(SDL_Window* window);

}
