#pragma once

#include <h4ck/core/IHarness.h>

#include <carb/settings/ISettings.h>

namespace h4ck
{

inline constexpr const char* kHideKeepsShell = "/exts/h4ck/terminals/hideDepth";

// Programmatic hide (window hide, layout restore). The tab close button does not use this.
struct HideKeepsShell
{
    carb::settings::ISettings* settings = nullptr;

    HideKeepsShell()
    {
        settings = carb::getCachedInterface<carb::settings::ISettings>();
        if (settings == nullptr)
        {
            return;
        }
        settings->setInt(kHideKeepsShell, settings->getAsInt(kHideKeepsShell) + 1);
    }

    ~HideKeepsShell()
    {
        if (settings == nullptr)
        {
            return;
        }
        int depth = settings->getAsInt(kHideKeepsShell);
        if (depth > 0)
        {
            --depth;
        }
        settings->setInt(kHideKeepsShell, depth);
    }

    HideKeepsShell(const HideKeepsShell&) = delete;
    HideKeepsShell& operator=(const HideKeepsShell&) = delete;
};

void installAppMenu(IHarness* harness);
void removeAppMenu();
bool layoutFileExists();
void saveDefaultLayout();
void requestLayoutReapplyAfterShellRestore();

} // namespace h4ck
