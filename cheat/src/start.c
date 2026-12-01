/* start.c - dylib entry point
 *
 * 起動セーフモード:
 *   起動時に Documents/ko_boot を読み、値が 0 より大きければ「前回は初期化の途中で
 *   落ちた」と判断して、危険な初期化（interpose / Python フック）をスキップする。
 *   0.6 秒後に値を +1 し、15 秒後に 0 へ戻す。落ちれば次回は必ず最小構成で起動する。
 */
#include "ko.h"

extern int ko_boot_load(void);
extern void ko_boot_store(int value);

__attribute__((constructor)) static void ko_init(void)
{
    /* make sure the frameworks we talk to are mapped */
    dlopen("/System/Library/Frameworks/UIKit.framework/UIKit", RTLD_LAZY);
    dlopen("/System/Library/Frameworks/Foundation.framework/Foundation", RTLD_LAZY);
    dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY);

    int prev = ko_boot_load();
    ko_boot_store(prev + 1);

    ko_ui_start(); /* cfg を初期化し cfg.safe を決める */
    ko_sh.cfg.safe = prev > 0;
    if (!prev)
        ko_cloak_install();
}
