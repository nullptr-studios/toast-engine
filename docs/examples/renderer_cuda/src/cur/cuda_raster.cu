/**
 * @file cuda_raster.cu
 * @brief The raster stage as a CUDA kernel: one thread per pixel.
 *
 * The CPU version loops triangle by triangle and, inside, pixel by pixel. On
 * the GPU we turn the loops around: every thread owns one pixel and walks the
 * whole triangle list. No two threads ever write the same pixel, so there's no
 * depth-buffer race to solve, and the depth "buffer" is a register.
 */

#include "cur/cuda_raster.hpp"

#include <cuda_runtime.h>

namespace cur {

namespace _detail {

static GpuTriangle* g_triangles = nullptr;    ///< Device copy of the triangle list.
static int g_triangle_capacity = 0;
static unsigned* g_pixels = nullptr;          ///< Device color buffer.
static int g_pixel_capacity = 0;
static cudaError_t g_last = cudaSuccess;

/// Remembers a failed call; true when it succeeded.
static bool ok(cudaError_t result) {
	if (result != cudaSuccess) {
		g_last = result;
		return false;
	}
	return true;
}

__device__ float edge(float ax, float ay, float bx, float by, float px, float py) {
	return ((bx - ax) * (py - ay)) - ((by - ay) * (px - ax));
}

__device__ unsigned pack(float r, float g, float b) {
	const unsigned ri = static_cast<unsigned>(fminf(fmaxf(r, 0.0f), 1.0f) * 255.0f + 0.5f);
	const unsigned gi = static_cast<unsigned>(fminf(fmaxf(g, 0.0f), 1.0f) * 255.0f + 0.5f);
	const unsigned bi = static_cast<unsigned>(fminf(fmaxf(b, 0.0f), 1.0f) * 255.0f + 0.5f);
	return 0xFF000000u | (ri << 16) | (gi << 8) | bi;
}

//! [cu_kernel]
__global__ void rasterKernel(const GpuTriangle* triangles, int count, unsigned clear, unsigned* pixels, int width, int height) {
	const int x = static_cast<int>((blockIdx.x * blockDim.x) + threadIdx.x);
	const int y = static_cast<int>((blockIdx.y * blockDim.y) + threadIdx.y);
	if (x >= width || y >= height) {
		return;    // the grid is rounded up to whole blocks; these threads are past the edge
	}
	const float px = static_cast<float>(x) + 0.5f;
	const float py = static_cast<float>(y) + 0.5f;

	float nearest = 1.0f;    // this pixel's depth buffer
	unsigned color = clear;
	for (int i = 0; i < count; ++i) {
		const GpuTriangle& t = triangles[i];
		if (px < t.min_x || px > t.max_x || py < t.min_y || py > t.max_y) {
			continue;
		}
		const float w0 = edge(t.x[1], t.y[1], t.x[2], t.y[2], px, py) * t.inv_area;
		const float w1 = edge(t.x[2], t.y[2], t.x[0], t.y[0], px, py) * t.inv_area;
		const float w2 = edge(t.x[0], t.y[0], t.x[1], t.y[1], px, py) * t.inv_area;
		if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) {
			continue;
		}
		const float depth = (w0 * t.depth[0]) + (w1 * t.depth[1]) + (w2 * t.depth[2]);
		if (depth < 0.0f || depth >= nearest) {
			continue;
		}
		nearest = depth;
		color = pack(
		    (w0 * t.r[0]) + (w1 * t.r[1]) + (w2 * t.r[2]),
		    (w0 * t.g[0]) + (w1 * t.g[1]) + (w2 * t.g[2]),
		    (w0 * t.b[0]) + (w1 * t.b[1]) + (w2 * t.b[2])
		);
	}
	pixels[(y * width) + x] = color;    // one write per pixel, no matter how many triangles touched it
}

//! [cu_kernel]

}

using namespace _detail;

auto cudaRasterInit() -> bool {
	int devices = 0;
	if (!ok(cudaGetDeviceCount(&devices)) || devices == 0) {
		return false;
	}
	return ok(cudaSetDevice(0));
}

//! [cu_draw]
auto cudaRasterDraw(const GpuTriangle* triangles, int count, unsigned clear, unsigned* pixels, int width, int height) -> bool {
	// grow the device buffers when the scene or the window outgrew them
	if (count > g_triangle_capacity) {
		cudaFree(g_triangles);
		g_triangle_capacity = count * 2;
		if (!ok(cudaMalloc(&g_triangles, sizeof(GpuTriangle) * g_triangle_capacity))) {
			g_triangle_capacity = 0;
			return false;
		}
	}
	const int pixel_count = width * height;
	if (pixel_count > g_pixel_capacity) {
		cudaFree(g_pixels);
		g_pixel_capacity = pixel_count;
		if (!ok(cudaMalloc(&g_pixels, sizeof(unsigned) * pixel_count))) {
			g_pixel_capacity = 0;
			return false;
		}
	}

	if (count > 0 && !ok(cudaMemcpy(g_triangles, triangles, sizeof(GpuTriangle) * count, cudaMemcpyHostToDevice))) {
		return false;
	}
	// 16 x 16 threads per block; enough blocks to cover every pixel
	const dim3 block(16, 16);
	const dim3 grid((width + block.x - 1) / block.x, (height + block.y - 1) / block.y);
	rasterKernel<<<grid, block>>>(g_triangles, count, clear, g_pixels, width, height);
	if (!ok(cudaGetLastError())) {
		return false;
	}
	// a blocking copy: it waits for the kernel to finish first
	return ok(cudaMemcpy(pixels, g_pixels, sizeof(unsigned) * pixel_count, cudaMemcpyDeviceToHost));
}

//! [cu_draw]

void cudaRasterRelease() {
	cudaFree(g_triangles);
	cudaFree(g_pixels);
	g_triangles = nullptr;
	g_pixels = nullptr;
	g_triangle_capacity = 0;
	g_pixel_capacity = 0;
}

auto cudaRasterError() -> const char* {
	return cudaGetErrorString(g_last);
}

}
