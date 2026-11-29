/* start.c - dylib entry point */
#include "ko.h"

__attribute__((constructor)) static void ko_init(void)
{
    /* make sure the frameworks we talk to are mapped */
    dlopen("/System/Library/Frameworks/UIKit.framework/UIKit", RTLD_LAZY);
    dlopen("/System/Library/Frameworks/Foundation.framework/Foundation", RTLD_LAZY);
    dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY);

    ko_ui_start();
    ko_cloak_install();
}
