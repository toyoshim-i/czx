// Web build only. The CSCP cores write a disk image when it is ejected or the machine is
// closed, but a browser tab usually goes away without either.
#pragma once

#include "vm/device.h"
#include "vm/disk.h"
#include "vm/mb8877.h"
#ifdef _MZ700
#include "vm/mz700/quickdisk.h"
#endif

#include <memory>

// Call once per frame. Saves modified disks after about a second without disk access.
// Closing a copy writes the image and leaves the inserted disk and the drive untouched.
inline void flush_disks_when_idle(VM* vm, bool accessed) {
    static int idle_frames = -1;  // -1: nothing accessed since the last flush
    if (accessed) {
        idle_frames = 0;
        return;
    }
    if (idle_frames < 0 || ++idle_frames < 60) return;
    idle_frames = -1;
    for (DEVICE* dev = vm->first_device; dev; dev = dev->next_device) {
        if (auto* fdc = dynamic_cast<MB8877*>(dev)) {
            for (int drv = 0; drv < MAX_DRIVE; ++drv) {
                if (fdc->is_disk_inserted(drv)) std::make_unique<DISK>(*fdc->get_disk_handler(drv))->close();
            }
        }
#ifdef _MZ700
        if (auto* qd = dynamic_cast<QUICKDISK*>(dev)) std::make_unique<QUICKDISK>(*qd)->release();
#endif
    }
}
