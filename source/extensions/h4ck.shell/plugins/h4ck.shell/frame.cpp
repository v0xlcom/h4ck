#include "frame.h"

#include "glyph_atlas.h"

#include <cuda_runtime.h>

#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#if __has_include(<nvToolsExt.h>)
#include <nvToolsExt.h>
struct H4ckNvtxRange
{
    explicit H4ckNvtxRange(const char* name)
    {
        nvtxRangePushA(name);
    }
    ~H4ckNvtxRange()
    {
        nvtxRangePop();
    }
};
#define H4CK_NVTX(name) H4ckNvtxRange h4ck_nvtx_range{name}
#elif __has_include(<nvtx3/nvtx3.hpp>)
#include <nvtx3/nvtx3.hpp>
#define H4CK_NVTX(name) nvtx3::scoped_range h4ck_nvtx_range{name}
#else
#define H4CK_NVTX(name)
#endif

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
                             void* stream);

namespace h4ck
{

struct Presenter
{
    void* frames[2] = { nullptr, nullptr };
    size_t frameCapacity = 0;
    int which = 0;
    int cols = 0;
    int rows = 0;
    void* cells = nullptr;
    size_t cellBytes = 0;
    cudaStream_t stream = nullptr;
    std::vector<std::pair<void*, int>> retired;
};

void retireBuffer(Presenter* presenter, void* ptr)
{
    if (ptr != nullptr)
    {
        presenter->retired.emplace_back(ptr, 0);
    }
}

void sweepRetired(Presenter* presenter)
{
    for (auto it = presenter->retired.begin(); it != presenter->retired.end();)
    {
        ++it->second;
        if (it->second < 8)
        {
            ++it;
            continue;
        }
        cudaFree(it->first);
        it = presenter->retired.erase(it);
    }
}

Presenter* presenterCreate()
{
    if (!atlasStart())
    {
        return nullptr;
    }
    auto* presenter = new Presenter();
    cudaStreamCreate(&presenter->stream);
    return presenter;
}

void presenterDestroy(Presenter* presenter)
{
    if (presenter == nullptr)
    {
        return;
    }
    cudaStreamDestroy(presenter->stream);
    cudaFree(presenter->cells);
    cudaFree(presenter->frames[0]);
    cudaFree(presenter->frames[1]);
    for (const auto& retired : presenter->retired)
    {
        cudaFree(retired.first);
    }
    delete presenter;
    atlasStop();
}

bool presenterPaint(Presenter* presenter,
                    const Cell* cells,
                    int cols,
                    int row0,
                    int rowCount,
                    int fullRows,
                    omni::ui::ByteImageProvider* provider)
{
    if (presenter == nullptr || provider == nullptr || cols < 1 || fullRows < 1 || rowCount < 1)
    {
        return false;
    }
    H4CK_NVTX("h4ck.present");
    static std::mutex gpu;
    std::lock_guard<std::mutex> lock(gpu);
    sweepRetired(presenter);
    const int cellWidth = atlasCellWidth();
    const int cellHeight = atlasCellHeight();
    const int width = cols * cellWidth;
    const int height = fullRows * cellHeight;
    const size_t frameBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    const bool resized = presenter->cols != cols || presenter->rows != fullRows;
    if (resized && frameBytes > presenter->frameCapacity)
    {
        // A quarter more than needed, so growing the window a little does not allocate again.
        const size_t capacity = frameBytes + frameBytes / 4u;
        retireBuffer(presenter, presenter->frames[0]);
        retireBuffer(presenter, presenter->frames[1]);
        presenter->frames[0] = nullptr;
        presenter->frames[1] = nullptr;
        presenter->frameCapacity = 0;
        presenter->cols = 0;
        presenter->rows = 0;
        if (cudaMalloc(&presenter->frames[0], capacity) != cudaSuccess)
        {
            presenter->frames[0] = nullptr;
        }
        if (cudaMalloc(&presenter->frames[1], capacity) != cudaSuccess)
        {
            presenter->frames[1] = nullptr;
        }
        if (presenter->frames[0] == nullptr || presenter->frames[1] == nullptr)
        {
            retireBuffer(presenter, presenter->frames[0]);
            retireBuffer(presenter, presenter->frames[1]);
            presenter->frames[0] = nullptr;
            presenter->frames[1] = nullptr;
            return false;
        }
        presenter->frameCapacity = capacity;
    }
    if (resized)
    {
        // Only the frame painted now. Kit may still read the other one, and the next paint overwrites it.
        cudaMemsetAsync(presenter->frames[presenter->which], 0, frameBytes, presenter->stream);
        presenter->cols = cols;
        presenter->rows = fullRows;
    }
    std::vector<uint32_t> packed(static_cast<size_t>(rowCount) * cols * 4u);
    for (int i = 0; i < rowCount * cols; ++i)
    {
        const Cell& cell = cells[i];
        const int style = static_cast<int>((cell.flags & 1u) | ((cell.flags & 32u) != 0u ? 2u : 0u));
        const uint32_t slot = atlasSlot(cell.codepoint, style);
        uint32_t* gpu = packed.data() + static_cast<size_t>(i) * 4u;
        gpu[0] = slot;
        gpu[1] = cell.fg;
        gpu[2] = cell.bg;
        gpu[3] = cell.flags;
    }
    const size_t bytes = packed.size() * sizeof(uint32_t);
    if (presenter->cellBytes < bytes)
    {
        cudaFree(presenter->cells);
        presenter->cells = nullptr;
        if (cudaMalloc(&presenter->cells, bytes) != cudaSuccess)
        {
            presenter->cellBytes = 0;
            return false;
        }
        presenter->cellBytes = bytes;
    }
    cudaMemcpyAsync(presenter->cells, packed.data(), bytes, cudaMemcpyHostToDevice, presenter->stream);
    atlasUpload(presenter->stream);
    void* frame = presenter->frames[presenter->which];
    if (!resized && (row0 != 0 || rowCount != fullRows))
    {
        cudaMemcpyAsync(frame, presenter->frames[presenter->which ^ 1], frameBytes, cudaMemcpyDeviceToDevice, presenter->stream);
    }
    void* atlas = atlasDevice();
    if (frame == nullptr || atlas == nullptr || presenter->cells == nullptr)
    {
        return false;
    }
    h4ck_compose(frame, width, presenter->cells, cols, row0, rowCount, atlas, atlasWidth(), cellWidth, cellHeight,
                 atlasColumns(), atlasHeight(), presenter->stream);
    if (cudaStreamSynchronize(presenter->stream) != cudaSuccess)
    {
        return false;
    }
    provider->setBytesDataFromGPU(static_cast<const uint8_t*>(frame), carb::Uint2{ static_cast<uint32_t>(width), static_cast<uint32_t>(height) });
    presenter->which ^= 1;
    return true;
}

} // namespace h4ck
