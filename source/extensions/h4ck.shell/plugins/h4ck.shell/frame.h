#pragma once

#include <h4ck/core/IHarness.h>

#include <omni/ui/ImageProvider/ByteImageProvider.h>

namespace h4ck
{

struct Presenter;

Presenter* presenterCreate();
void presenterDestroy(Presenter* presenter);
bool presenterPaint(Presenter* presenter,
                    const Cell* cells,
                    int cols,
                    int row0,
                    int rowCount,
                    int fullRows,
                    omni::ui::ByteImageProvider* provider);

} // namespace h4ck
