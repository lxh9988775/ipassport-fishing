# -*- coding: utf-8 -*-
"""由 V3 试玩版提取 5 张内嵌精灵 → 组装 V4 试玩版（四蚊性+蚊谱 / 续香 / 首局教学 / 段位挑战榜）。

源：build/mosquito_ui/灯下拍蚊_水墨试玩版V3.html（5 个 data:image/png;base64）
模板：tools/mosquito_v4_template.html（__APP_JS__ 占位）
逻辑：tools/mosquito_v4_app.js（__MOSQ_DATA__ / __FRONT_DATA__ 占位）
产物：build/mosquito_ui/灯下拍蚊_水墨试玩版V4.html
只做文本组装，不改任何精灵字节；V3 文件本身不动。
"""
import io
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UI = os.path.join(ROOT, "build", "mosquito_ui")
V3 = os.path.join(UI, "灯下拍蚊_水墨试玩版V3.html")
V4 = os.path.join(UI, "灯下拍蚊_水墨试玩版V4.html")
TPL = os.path.join(ROOT, "tools", "mosquito_v4_template.html")
APP = os.path.join(ROOT, "tools", "mosquito_v4_app.js")


def main():
    v3 = io.open(V3, encoding="utf-8").read()
    uris = re.findall(r"data:image/png;base64,[A-Za-z0-9+/=]+", v3)
    assert len(uris) == 5, "V3 应有 5 个内嵌精灵，实际 %d" % len(uris)
    mosq = "[" + ", ".join("'%s'" % u for u in uris[:4]) + "]"
    front = "'%s'" % uris[4]

    app = io.open(APP, encoding="utf-8").read()
    assert "__MOSQ_DATA__" in app and "__FRONT_DATA__" in app
    assert "</script" not in app.lower()
    # 占位符都放单引号串位置：把 __MOSQ_DATA__ 整段换成 [...]
    app = app.replace("const MOSQ = __MOSQ_DATA__;", "const MOSQ = " + mosq + ";")
    app = app.replace("const FRONT = __FRONT_DATA__;", "const FRONT = " + front + ";")
    assert "__MOSQ_DATA__" not in app and "__FRONT_DATA__" not in app

    tpl = io.open(TPL, encoding="utf-8").read()
    assert "__APP_JS__" in tpl
    out = tpl.replace("__APP_JS__", app)
    io.open(V4, "w", encoding="utf-8", newline="\n").write(out)
    print("V4 写出:", V4, len(out), "chars")
    # 自检：5 个精灵都在，V3 仍在
    assert io.open(V3, encoding="utf-8").read()[:9] == "<!DOCTYPE"
    assert len(re.findall(r"data:image/png;base64,", out)) == 5
    print("精灵数 5 OK；V3 未改动")


if __name__ == "__main__":
    main()
