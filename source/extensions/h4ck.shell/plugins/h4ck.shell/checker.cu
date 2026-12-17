#include <cuda_runtime.h>
#include <stdint.h>

__global__ void h4ck_fill_checker(uchar4* out, int width, int height)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= width || y >= height)
    {
        return;
    }
    const bool on = (((x >> 4) ^ (y >> 4)) & 1) != 0;
    out[y * width + x] = on ? make_uchar4(232, 232, 232, 255) : make_uchar4(24, 24, 24, 255);
}

extern "C" int h4ck_checker_alloc(void** out, int width, int height)
{
    void* device = nullptr;
    cudaError_t err = cudaMalloc(&device, (size_t)width * (size_t)height * 4u);
    if (err != cudaSuccess)
    {
        return (int)err;
    }
    const dim3 block(16, 16);
    const dim3 grid((width + 15) / 16, (height + 15) / 16);
    h4ck_fill_checker<<<grid, block>>>((uchar4*)device, width, height);
    err = cudaDeviceSynchronize();
    if (err != cudaSuccess)
    {
        cudaFree(device);
        return (int)err;
    }
    *out = device;
    return 0;
}

extern "C" void h4ck_checker_free(void* device)
{
    if (device)
    {
        cudaFree(device);
    }
}
