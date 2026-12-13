// Standalone CPU-only checks. Do not initialize the engine or query a GPU.
#include "../../TomCat/src/TomCat/Renderer/LightGridLayout.h"
#include "../../TomCat/src/TomCat/Renderer/ScreenLightingBudget.h"
#include "../../Player/TomCatPlayer/src/PlayerMemory.h"
#include <cassert>
#include <climits>

using TomCat::LightGridLayout::Fits;
using TomCat::LightGridLayout::FitsClustered;
using TomCat::LightGridLayout::ChooseSlicesZ;
using TomCat::FitsScreenLightingBudget;
using TomCat::ScreenLightingDepthLevels;
static_assert(Fits(1,1,0,1,1,1,1024,1));
static_assert(Fits(120,68,1024,4097,1025,4097,1024,140));
static_assert(!Fits(120,68,1024,4097,1025,4097,1024,139));
static_assert(!Fits(1,1,1025,4101,1026,4101,1024,5));
static_assert(!Fits(1,1,1,5,1,5,1024,1));
static_assert(!Fits(1,1,1,5,2,4,1024,1));
static_assert(!Fits(INT_MAX,INT_MAX,INT_MAX,1,1,1,1024,4096));
static_assert(!Fits(512,512,0,1,1,1,1024,4096));
static_assert(!Fits(1,1,-1,-3,0,0,1024,1));
static_assert(ChooseSlicesZ(120,68) == 24);
static_assert(ChooseSlicesZ(240,135) == 8);
static_assert(FitsClustered(120,68,24,256,1028,98948,1048576,514,1028,1024,353));
static_assert(!FitsClustered(120,68,24,256,1028,98948,1048576,514,1028,1024,352));
static_assert(!FitsClustered(120,68,24,256,1028,98948,1048577,514,1028,1024,400));
static_assert(ScreenLightingDepthLevels(1920,1080) == 5);
static_assert(ScreenLightingDepthLevels(128,128) == 3);
static_assert(FitsScreenLightingBudget(1919,1079,false,true));
static_assert(FitsScreenLightingBudget(3840,2160,true,true));
static_assert(!FitsScreenLightingBudget(0,1,false,false));
static_assert(!FitsScreenLightingBudget(8192,8192,false,false));
static_assert(!FitsScreenLightingBudget(UINT32_MAX,UINT32_MAX,true,true));

int main() {
    TomCat::PlayerMemory sample;
    assert(sample.StopReason());
    sample.Working = sample.Private = sample.GiB;
    sample.Free = sample.GiB;
    sample.Budget = 10000;
    sample.Local = 8499;
    assert(!sample.StopReason());
    sample.Local = 8500;
    assert(sample.StopReason());
    sample.Local = 0;
    --sample.Free;
    assert(sample.StopReason());
    sample.Free = 2*sample.GiB;
    sample.Private = 4*sample.GiB;
    assert(sample.StopReason());
    sample.Private = 0;
    sample.Working = 4*sample.GiB;
    assert(sample.StopReason());
}
