#pragma once

#include <stdint.h>

namespace h4ck
{

bool atlasStart();
void atlasStop();
int atlasCellWidth();
int atlasCellHeight();
// style bit 0 is bold, bit 1 is italic.
uint32_t atlasSlot(uint32_t codepoint, int style);
void atlasUpload(void* stream);
void* atlasDevice();
int atlasWidth();
int atlasHeight();
int atlasColumns();

} // namespace h4ck
