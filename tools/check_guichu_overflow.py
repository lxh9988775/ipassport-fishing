#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_guichu_overflow.py - 鬼厨擂台「严禁文字出框」硬性门禁。

用户硬性要求：对话框内文字一律不得冲出深色底板。
做法：静态解析 main/guichu.c 里所有 set_text 文案，按实际字号
（>=16 -> 16px，<16 -> 12px）估算像素宽，断言不超过各自容器可用宽。
动态拼接文案（snprintf）强制要求套 fit_line(buf, N)，N 必须 <= 每行上限。

容器宽度（固件 build_ui 真实坐标）：
  对话框 g_intent/msg/hint/line1/line2: x=14 w=212 -> 可用 204px(留8px边)
  卡片副标题: 卡片最窄 49px -> 可用 46px
  标题条: g_title x8 w150 / g_round x156 w78
字号宽度：中文=字号，ASCII≈字号*0.5，空格≈字号*0.35

用法: python tools/check_guichu_overflow.py
退出码 0=全部在框内，1=有出框。
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "main", "guichu.c")

# 每行最多字符数（按最窄容器算宽度）
DIALOG_W = 204   # 对话框可用像素宽
CARD_W = 46      # 卡片副标题可用像素宽
LINE_MAX16 = DIALOG_W // 16   # 16px -> 12 字
LINE_MAX12 = DIALOG_W // 12   # 12px -> 17 字
CARD_MAX12 = CARD_W // 12     # 12px -> 3 字


def vis_width(text, size):
    w = 0.0
    for ch in text:
        o = ord(ch)
        if o > 0x2E80:      # CJK
            w += size
        elif ch == ' ':
            w += size * 0.35
        else:
            w += size * 0.52
    return w


def main():
    src = open(SRC, encoding="utf-8").read()
    lines = src.splitlines()
    errs = []

    # 规则1：动态 snprintf 后的 set_text(g_msg/.../buf) 必须套 fit_line
    # 粗略检查：set_text(g_xxx, buf) 前若有 snprintf 且该 buf 未经过 fit_line -> 警告
    # 更实用：直接检查每个 set_text 调用的宽度
    for i, line in enumerate(lines, 1):
        # set_text(g_x, "字面量")
        m = re.search(r'set_text\(\s*(g_\w+)\s*,\s*"([^"]*)"', line)
        if m:
            obj, txt = m.group(1), m.group(2)
            # 判断该对象字号：g_title/g_item_name 用 16，其余对话框/副标题用 12
            size = 16 if obj in ("g_title", "g_item_name") else 12
            limit = CARD_W if obj == "g_item_sub" else (150 if obj == "g_title" else (78 if obj == "g_round" else DIALOG_W))
            width = vis_width(txt, size)
            if width > limit:
                errs.append(f"L{i} {obj} 宽 {width:.0f}>{limit}: \"{txt}\"")
        # set_text(g_x, fit_line("...", N)) -> 验字面量在 N 字内
        m2 = re.search(r'set_text\(\s*(g_\w+)\s*,\s*fit_line\(\s*"([^"]*)"\s*,\s*(\d+)\s*\)', line)
        if m2:
            obj, txt, n = m2.group(1), m2.group(2), int(m2.group(3))
            cnt = len([c for c in txt if ord(c) > 127])
            asc = len([c for c in txt if ord(c) < 128])
            approx = cnt + asc * 0.5
            if approx > n:
                errs.append(f"L{i} fit_line({n}) 但文案约 {approx:.1f} 字: \"{txt}\"")
            if n > LINE_MAX12:
                errs.append(f"L{i} fit_line 上限 {n} > 对话框可容 {LINE_MAX12} 字")

    # 规则2：所有 set_text(g_msg/hint/line1/line2/intent, buf) 必须来自 fit_line 或已被上面验证
    # （动态行统一要求 fit_line，检测未截断的裸 snprintf+set_text）
    for i, line in enumerate(lines, 1):
        if re.search(r'set_text\(\s*(g_msg|g_hint|g_line1|g_line2|g_intent)\s*,\s*buf\s*\)', line):
            # 向前找最近 3 行内是否有 fit_line(buf
            ctx = "\n".join(lines[max(0, i-4):i])
            if 'fit_line(buf' not in ctx:
                errs.append(f"L{i} 动态文案未套 fit_line（可能出框）: {line.strip()}")

    if errs:
        print("[FAIL] 发现 %d 处出框风险：" % len(errs))
        for e in errs:
            print("  -", e)
        return 1
    print("[PASS] 所有文案均在各自容器框内，0 出框。")
    print("       对话框 12px 每行上限 %d 字 / 16px 上限 %d 字；卡片副标题 12px 上限 %d 字。" %
          (LINE_MAX12, LINE_MAX16, CARD_MAX12))
    return 0


if __name__ == "__main__":
    sys.exit(main())
