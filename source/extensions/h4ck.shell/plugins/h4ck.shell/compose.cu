#include <cuda_runtime.h>
#include <stdint.h>

__global__ void h4ck_compose_kernel(uchar4* frame,
                                    int frameWidth,
                                    const uint32_t* cells,
                                    int cols,
                                    int row0,
                                    int rowCount,
                                    const unsigned char* atlas,
                                    int atlasWidth,
                                    int cellWidth,
                                    int cellHeight,
                                    int atlasCols,
                                    int atlasHeight)
{
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    const int bandHeight = rowCount * cellHeight;
    if (x >= frameWidth || y >= bandHeight || atlas == nullptr || atlasWidth < 1 || atlasHeight < 1 ||
        cellWidth < 1 || cellHeight < 1 || atlasCols < 1)
    {
        return;
    }
    const int col = x / cellWidth;
    const int localRow = y / cellHeight;
    const int localX = x - col * cellWidth;
    const int localY = y - localRow * cellHeight;
    const int frameY = (row0 + localRow) * cellHeight + localY;
    uchar4 pixel = make_uchar4(0x3F, 0x3F, 0x3F, 255);
    if (col < cols)
    {
        const uint32_t* cell = cells + (static_cast<size_t>(localRow) * cols + col) * 4u;
        uint32_t fg = cell[1];
        uint32_t bg = cell[2];
        const uint32_t flags = cell[3];
        if (flags & 4u)
        {
            const uint32_t swap = fg;
            fg = bg;
            bg = swap;
        }
        if (flags & 8u)
        {
            const uint32_t swap = fg;
            fg = bg;
            bg = swap;
        }
        const int fr = static_cast<int>((fg >> 16) & 255);
        const int fgGreen = static_cast<int>((fg >> 8) & 255);
        const int fb = static_cast<int>(fg & 255);
        const int br = static_cast<int>((bg >> 16) & 255);
        const int bgGreen = static_cast<int>((bg >> 8) & 255);
        const int bb = static_cast<int>(bg & 255);
        const int slot = static_cast<int>(cell[0]);
        const int slotX = (slot % atlasCols) * cellWidth;
        const int slotY = (slot / atlasCols) * cellHeight;
        if (slotX < 0 || slotY < 0 || slotX + localX >= atlasWidth || slotY + localY >= atlasHeight)
        {
            frame[frameY * frameWidth + x] = pixel;
            return;
        }
        const unsigned char* coverage = atlas + (static_cast<size_t>(slotY + localY) * atlasWidth + slotX + localX) * 3u;
        const int invR = 255 - coverage[0];
        const int invG = 255 - coverage[1];
        const int invB = 255 - coverage[2];
        pixel.x = static_cast<unsigned char>((br * invR + fr * coverage[0]) / 255);
        pixel.y = static_cast<unsigned char>((bgGreen * invG + fgGreen * coverage[1]) / 255);
        pixel.z = static_cast<unsigned char>((bb * invB + fb * coverage[2]) / 255);
        pixel.w = 255;
        if ((flags & 2u) && localY >= cellHeight - 2)
        {
            pixel.x = static_cast<unsigned char>(fr);
            pixel.y = static_cast<unsigned char>(fgGreen);
            pixel.z = static_cast<unsigned char>(fb);
        }
        if ((flags & 64u) && localY >= cellHeight / 2 - 1 && localY <= cellHeight / 2)
        {
            pixel.x = static_cast<unsigned char>(fr);
            pixel.y = static_cast<unsigned char>(fgGreen);
            pixel.z = static_cast<unsigned char>(fb);
        }
    }
    frame[frameY * frameWidth + x] = pixel;
}

extern "C" void h4ck_compose(void* frame,
                             int frameWidth,
                             const void* cells,
                             int cols,
                             int row0,
                             int rowCount,
                             const void* atlas,
                             int atlasWidth,
                             int cellWidth,
                             int cellHeight,
                             int atlasCols,
                             int atlasHeight,
                             void* stream)
{
    if (rowCount <= 0 || cols <= 0)
    {
        return;
    }
    const dim3 block(16, 16);
    const dim3 grid((frameWidth + 15) / 16, (rowCount * cellHeight + 15) / 16);
    h4ck_compose_kernel<<<grid, block, 0, static_cast<cudaStream_t>(stream)>>>(
        static_cast<uchar4*>(frame), frameWidth, static_cast<const uint32_t*>(cells), cols, row0, rowCount,
        static_cast<const unsigned char*>(atlas), atlasWidth, cellWidth, cellHeight, atlasCols, atlasHeight);
}
