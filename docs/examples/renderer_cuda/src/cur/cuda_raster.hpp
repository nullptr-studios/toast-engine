/**
 * @file cuda_raster.hpp
 * @brief The boundary between the extension (C++23, toast headers) and the CUDA code (nvcc, C++17)
 *
 * The engine is C++23, and nvcc ignores -std=c++23 when MSVC is its host
 * compiler. So nothing on this boundary uses the engine's headers: a plain
 * struct of floats and four functions.
 * cuda_raster.cu implements them; everything else in the extension is ordinary
 * C++ that never includes a CUDA header.
 */

#pragma once

namespace cur {

//! [cu_triangle]
/// A ScreenTriangle flattened for the GPU, with the per-triangle work done once on the CPU.
struct GpuTriangle {
	float x[3];        ///< Corner x in pixels.
	float y[3];        ///< Corner y in pixels.
	float depth[3];    ///< Corner depth, 0..1.
	float r[3];        ///< Corner red, 0..1.
	float g[3];        ///< Corner green, 0..1.
	float b[3];        ///< Corner blue, 0..1.
	float min_x;       ///< Bounding box in pixels, so most pixels reject a triangle with four compares.
	float min_y;
	float max_x;
	float max_y;
	float inv_area;    ///< 1 / (2 * signed area): turns edge values into barycentric weights.
};

//! [cu_triangle]

/**
 * @brief Checks for a CUDA device and picks the first one.
 * @return False when there's no device or no driver; draw on the CPU then.
 */
auto cudaRasterInit() -> bool;

/**
 * @brief Draws the triangles on the GPU and copies the finished frame into `pixels`.
 *
 * Device buffers are kept between calls and grow when needed.
 *
 * @param triangles  Host array of `count` triangles.
 * @param count      Number of triangles.
 * @param clear      Clear color, 0xAARRGGBB.
 * @param pixels     Host buffer of `width * height` pixels, overwritten.
 * @param width      Width in pixels.
 * @param height     Height in pixels.
 * @return False if a CUDA call failed, cudaRasterError() has the reason
 */
auto cudaRasterDraw(const GpuTriangle* triangles, int count, unsigned clear, unsigned* pixels, int width, int height) -> bool;

/// Frees the device buffers. Call before the extension unloads.
void cudaRasterRelease();

/// Text of the last CUDA error, for the log.
auto cudaRasterError() -> const char*;

}
