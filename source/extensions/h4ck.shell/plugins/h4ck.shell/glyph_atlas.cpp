#include "glyph_atlas.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_LCD_FILTER_H

#include <cuda_runtime.h>

#include <unordered_map>
#include <vector>

namespace h4ck
{
namespace
{

struct Atlas
{
    FT_Library library = nullptr;
    FT_Face regular = nullptr;
    FT_Face bold = nullptr;
    FT_Face italic = nullptr;
    FT_Face boldItalic = nullptr;
    FT_Face fallback = nullptr;
    int cellWidth = 8;
    int cellHeight = 14;
    int ascender = 11;
    int atlasWidth = 2048;
    int atlasHeight = 2048;
    int columns = 256;
    int nextSlot = 1;
    bool dirty = false;
    std::unordered_map<uint64_t, uint32_t> slots;
    std::vector<unsigned char> pixels;
    void* device = nullptr;
};

Atlas g_atlas;
int g_atlasUsers = 0;

void putPixel(int x, int y, unsigned char r, unsigned char g, unsigned char b)
{
    if (x < 0 || y < 0 || x >= g_atlas.atlasWidth || y >= g_atlas.atlasHeight)
    {
        return;
    }
    unsigned char* pixel = g_atlas.pixels.data() + (static_cast<size_t>(y) * g_atlas.atlasWidth + x) * 3u;
    pixel[0] = r;
    pixel[1] = g;
    pixel[2] = b;
}

void blit(FT_Bitmap& bitmap, int left, int top, int cellX, int cellY)
{
    const bool lcd = bitmap.pixel_mode == FT_PIXEL_MODE_LCD;
    const int pixWidth = lcd ? static_cast<int>(bitmap.width) / 3 : static_cast<int>(bitmap.width);
    for (unsigned int row = 0; row < bitmap.rows; ++row)
    {
        const int y = top + static_cast<int>(row);
        if (y < cellY || y >= cellY + g_atlas.cellHeight)
        {
            continue;
        }
        for (int col = 0; col < pixWidth; ++col)
        {
            const int x = left + col;
            if (x < cellX || x >= cellX + g_atlas.cellWidth)
            {
                continue;
            }
            unsigned char r = 0;
            unsigned char g = 0;
            unsigned char b = 0;
            if (lcd)
            {
                const unsigned char* src = bitmap.buffer + row * bitmap.pitch + static_cast<unsigned int>(col) * 3u;
                r = src[0];
                g = src[1];
                b = src[2];
            }
            else
            {
                r = g = b = bitmap.buffer[row * bitmap.pitch + static_cast<unsigned int>(col)];
            }
            putPixel(x, y, r, g, b);
        }
    }
}

bool loadFace(FT_Face* face, const char* path)
{
    if (FT_New_Face(g_atlas.library, path, 0, face) != 0)
    {
        return false;
    }
    return FT_Set_Char_Size(*face, 0, 10 * 64, 96, 96) == 0;
}

uint32_t raster(uint32_t codepoint, int style)
{
    const bool bold = (style & 1) != 0;
    const bool italic = (style & 2) != 0;
    FT_Face face = g_atlas.regular;
    if (bold && italic)
    {
        face = g_atlas.boldItalic;
    }
    else if (bold)
    {
        face = g_atlas.bold;
    }
    else if (italic)
    {
        face = g_atlas.italic;
    }
    if (FT_Get_Char_Index(face, codepoint) == 0)
    {
        face = g_atlas.fallback;
    }
    int load = FT_Load_Char(face, codepoint, FT_LOAD_RENDER | FT_LOAD_TARGET_LCD);
    if (load != 0)
    {
        load = FT_Load_Char(face, codepoint, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT);
    }
    if (load != 0)
    {
        return 0;
    }
    const int slot = g_atlas.nextSlot;
    const int rows = g_atlas.atlasHeight / g_atlas.cellHeight;
    if (slot / g_atlas.columns >= rows)
    {
        return 0;
    }
    ++g_atlas.nextSlot;
    const int cellX = (slot % g_atlas.columns) * g_atlas.cellWidth;
    const int cellY = (slot / g_atlas.columns) * g_atlas.cellHeight;
    const int left = cellX + face->glyph->bitmap_left;
    const int top = cellY + g_atlas.ascender - face->glyph->bitmap_top;
    blit(face->glyph->bitmap, left, top, cellX, cellY);
    g_atlas.dirty = true;
    return static_cast<uint32_t>(slot);
}

} // namespace

bool atlasStart()
{
    if (g_atlas.library != nullptr)
    {
        ++g_atlasUsers;
        return true;
    }
    if (FT_Init_FreeType(&g_atlas.library) != 0)
    {
        return false;
    }
    FT_Library_SetLcdFilter(g_atlas.library, FT_LCD_FILTER_DEFAULT);
    const char* regular = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf";
    const char* bold = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf";
    const char* italic = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Oblique.ttf";
    const char* boldItalic = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-BoldOblique.ttf";
    const char* fallback = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    if (!loadFace(&g_atlas.regular, regular) || !loadFace(&g_atlas.bold, bold) || !loadFace(&g_atlas.italic, italic) ||
        !loadFace(&g_atlas.boldItalic, boldItalic) || !loadFace(&g_atlas.fallback, fallback))
    {
        return false;
    }
    const FT_Pos ascender = g_atlas.regular->size->metrics.ascender;
    const FT_Pos descender = g_atlas.regular->size->metrics.descender;
    g_atlas.ascender = static_cast<int>((ascender + 32) / 64);
    g_atlas.cellHeight = static_cast<int>((ascender - descender + 32) / 64);
    if (g_atlas.cellHeight < 4)
    {
        g_atlas.cellHeight = 14;
    }
    g_atlas.cellWidth = static_cast<int>((g_atlas.regular->size->metrics.max_advance + 32) / 64);
    if (g_atlas.cellWidth < 4)
    {
        g_atlas.cellWidth = 8;
    }
    g_atlas.columns = g_atlas.atlasWidth / g_atlas.cellWidth;
    g_atlas.pixels.assign(static_cast<size_t>(g_atlas.atlasWidth) * g_atlas.atlasHeight * 3u, 0);
    if (cudaMalloc(&g_atlas.device, g_atlas.pixels.size()) != cudaSuccess)
    {
        return false;
    }
    g_atlasUsers = 1;
    return true;
}

void atlasStop()
{
    if (g_atlasUsers > 0)
    {
        --g_atlasUsers;
    }
    if (g_atlasUsers > 0)
    {
        return;
    }
    if (g_atlas.device != nullptr)
    {
        cudaFree(g_atlas.device);
        g_atlas.device = nullptr;
    }
    FT_Face* faces[] = { &g_atlas.fallback, &g_atlas.boldItalic, &g_atlas.italic, &g_atlas.bold, &g_atlas.regular };
    for (FT_Face* face : faces)
    {
        if (*face != nullptr)
        {
            FT_Done_Face(*face);
        }
    }
    if (g_atlas.library != nullptr)
    {
        FT_Done_FreeType(g_atlas.library);
    }
    g_atlas = Atlas{};
    g_atlasUsers = 0;
}

int atlasCellWidth()
{
    return g_atlas.cellWidth;
}

int atlasCellHeight()
{
    return g_atlas.cellHeight;
}

uint32_t atlasSlot(uint32_t codepoint, int style)
{
    if (codepoint < 32)
    {
        return 0;
    }
    const uint64_t key = (static_cast<uint64_t>(style & 3) << 32) | codepoint;
    const auto found = g_atlas.slots.find(key);
    if (found != g_atlas.slots.end())
    {
        return found->second;
    }
    const uint32_t slot = raster(codepoint, style);
    g_atlas.slots.emplace(key, slot);
    return slot;
}

void atlasUpload(void* stream)
{
    if (!g_atlas.dirty || g_atlas.device == nullptr)
    {
        return;
    }
    cudaMemcpyAsync(g_atlas.device, g_atlas.pixels.data(), g_atlas.pixels.size(), cudaMemcpyHostToDevice,
                    static_cast<cudaStream_t>(stream));
    g_atlas.dirty = false;
}

void* atlasDevice()
{
    return g_atlas.device;
}

int atlasWidth()
{
    return g_atlas.atlasWidth;
}

int atlasHeight()
{
    return g_atlas.atlasHeight;
}

int atlasColumns()
{
    return g_atlas.columns;
}

} // namespace h4ck
