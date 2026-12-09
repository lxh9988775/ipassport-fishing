# -*- coding: utf-8 -*-
"""把 build/fish_real/award_trophy.png（44x48 RGBA）烘焙成固件 C 资源。

与 gen_fishing_sonar_assets.py 同一条管线、同一套字节序约定：
  - ARGB8888 内存序 LVGL 是 B,G,R,A（不是 R,G,B,A）—— 用 a[...,[2,1,0,3]]。
  - 奖杯是小图 44x48，透明底，只覆盖屏幕中央一小块，不会触发整屏 alpha 发烫。
产物：
  assets/fishing/award_trophy.c  + 在 sonar_assets.h 追加 extern 声明。
未提交、未烧录。
"""
import os
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "build", "fish_real", "award_trophy.png")
OUT = os.path.join(ROOT, "assets", "fishing", "award_trophy.c")
HDR = os.path.join(ROOT, "assets", "fishing", "sonar_assets.h")


def argb8888_bytes(img):
    """LVGL 内存序是 B,G,R,A。"""
    a = np.asarray(img.convert("RGBA"))
    return a[..., [2, 1, 0, 3]].tobytes()


def fmt_bytes(data, per_line=16):
    return "\n".join(
        "    " + ", ".join("0x%02X" % b for b in data[i:i + per_line]) + ","
        for i in range(0, len(data), per_line)
    )


def main():
    if not os.path.exists(SRC):
        raise SystemExit("找不到奖杯源图：%s" % SRC)
    img = Image.open(SRC).convert("RGBA")
    w, h = img.size
    if (w, h) != (44, 48):
        raise SystemExit("奖杯尺寸应为 44x48，实际 %dx%d" % (w, h))
    data = argb8888_bytes(img)
    parts = [
        "// 本文件由 tools/gen_award_trophy.py 自动生成，请勿手工编辑。",
        "// 赛事晋级证书奖杯 44x48 ARGB8888 透明贴图，电脑试玩与固件同源。",
        '#include "lvgl.h"',
        "",
        "static const uint8_t award_trophy_map[] = {",
        fmt_bytes(data),
        "};",
        "",
        "const lv_image_dsc_t award_trophy = {",
        "    .header.magic = LV_IMAGE_HEADER_MAGIC,",
        "    .header.cf = LV_COLOR_FORMAT_ARGB8888,",
        "    .header.w = %d," % w,
        "    .header.h = %d," % h,
        "    .header.stride = %d," % (w * 4),
        "    .data_size = sizeof(award_trophy_map),",
        "    .data = award_trophy_map,",
        "};",
        "",
    ]
    with open(OUT, "w", encoding="utf-8", newline="\n") as fp:
        fp.write("\n".join(parts))

    # 追加 extern 声明（幂等）
    decl = "extern const lv_image_dsc_t award_trophy;"
    with open(HDR, "r", encoding="utf-8") as fp:
        hdr = fp.read()
    if decl not in hdr:
        anchor = "extern const lv_image_dsc_t sonar_fish_rest;"
        if anchor not in hdr:
            raise SystemExit("sonar_assets.h 结构异常：找不到 extern C 块锚点")
        hdr = hdr.replace(anchor, anchor + "\n" + decl, 1)
        with open(HDR, "w", encoding="utf-8", newline="\n") as fp:
            fp.write(hdr)
    print("saved %s (%d bytes) + extern in %s" % (OUT, len(data), HDR))


if __name__ == "__main__":
    main()
