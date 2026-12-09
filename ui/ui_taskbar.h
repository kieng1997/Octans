#ifndef OCTANS_UI_TASKBAR_H
#define OCTANS_UI_TASKBAR_H

#include "ui_internal.h"

namespace octans_ui {

struct TaskbarBatteryView {
    HICON icon;
    const octans_device_view_t *device;
};

void SyncTaskbarBattery(const TaskbarBatteryView *items, size_t count, bool dark);
void ShutdownTaskbarBattery();

} /* namespace octans_ui */

#endif /* OCTANS_UI_TASKBAR_H */
