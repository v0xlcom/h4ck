// Kit 110.4.2's dev headers include this file from omni.ui, and the dev package does not ship it.
// ImageProvider stores a DisplayWindowRect initialized with four floats, so the layout is four floats.
#pragma once

namespace carb
{
namespace imaging
{

struct DisplayWindowRect
{
    float left;
    float top;
    float right;
    float bottom;
};

class IMetadata;
class IImaging;

}
}
