#ifndef OCTANS_UI_TASKBAR_H
#define OCTANS_UI_TASKBAR_H

#include "ui_internal.h"

namespace octans_ui {

struct TaskbarBatteryView {
    HICON icon;
    const octans_device_view_t *device; /* nullptr => standalone Octans Logo capsule */
    const wchar_t *tooltip;             /* hover tooltip text matching system tray */
};

/* Sync taskbar battery capsules. Returns true if the taskbar widget is available on the
 * selected display (visible or temporarily hidden only by a fullscreen app). */
bool SyncTaskbarBattery(const TaskbarBatteryView *items, size_t count, bool dark);
bool IsTaskbarBatteryAvailable();
bool IsTaskbarBatteryActive();
bool TaskbarGetAnchorPoint(POINT *out_pt);
void OnTaskbarRefreshTimer();
void OnTaskbarProbeDone();
void ShutdownTaskbarBattery();

} /* namespace octans_ui */

#endif /* OCTANS_UI_TASKBAR_H */
