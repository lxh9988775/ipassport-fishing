# -*- coding: utf-8 -*-
"""生成《十八平米》M0 v2 灰盒单文件原型：活猫 + 会变的屋子 + 同帧反馈。"""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "十八平米_灰盒原型.html"
LOGIC = ROOT / "build" / "spm" / "_graybox_main.js"
UI = ROOT / "build" / "spm" / "_graybox_ui_v4.js"
FRAMES = ROOT / "build" / "spm" / "spm_cat_frames_small.txt"
BG = ROOT / "build" / "spm" / "spm_room_bg.txt"

HTML = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>十八平米 · M0 灰盒</title>
<style>
:root{--amber:#E8B260;--teal:#8FBFAE;--line:#E0DACC;--ink:#24262B;--muted:#6B6A66;--bg:#F4F1EA}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font-family:"Microsoft YaHei","PingFang SC",sans-serif;font-size:14px}
.wrap{max-width:1080px;margin:0 auto;padding:22px 20px 48px}
header h1{margin:0;font-size:26px;letter-spacing:1px}
header .tag{margin:6px 0 18px;color:var(--muted);font-size:13px}
.stage{display:flex;gap:26px;align-items:flex-start;flex-wrap:wrap}
.frame{width:480px;height:640px;position:relative;background:#0c1018;border-radius:10px;box-shadow:0 10px 30px rgba(20,20,20,.22);overflow:hidden}
.screen{width:240px;height:320px;transform:scale(2);transform-origin:top left;position:relative;overflow:hidden;
  background-image:url("__BG__");background-size:240px 320px;color:#E6DCCB}
.screen:after{content:"";position:absolute;inset:0;pointer-events:none;box-shadow:inset 0 0 0 1px #242a34}
/* 猫：独立活动对象 */
.cat{position:absolute;left:58px;top:56px;width:126px;height:228px;cursor:pointer;z-index:3;
  transform-origin:50% 88%;transition:transform .5s cubic-bezier(.3,.8,.4,1),filter .4s;filter:drop-shadow(0 6px 10px rgba(0,0,0,.5))}
.cat img{width:100%;height:100%;display:block;transition:opacity .12s}
.act-breathe{animation:breathe 3.4s ease-in-out infinite}
.act-tail{animation:tail 1.3s ease-in-out infinite}
.act-look{animation:look 1.5s ease-in-out}
.act-stretch{animation:stretch 1.2s cubic-bezier(.3,.7,.4,1)}
.act-perked{animation:perked .9s ease-out}
.act-rub{animation:rub 1.1s ease-in-out}
.act-squint{animation:squint 1.1s ease-in-out}
.act-turn{animation:turn 1.1s ease-in-out}
.act-sleep{animation:sleep 3s ease-in-out infinite}
.mood-low{filter:drop-shadow(0 6px 10px rgba(0,0,0,.5)) saturate(.65) brightness(.82)}
@keyframes breathe{0%,100%{transform:scale(1,1)}50%{transform:scale(1.015,1.022)}}
@keyframes tail{0%,100%{transform:skewX(0deg) rotate(0deg)}30%{transform:skewX(2deg) rotate(1deg)}70%{transform:skewX(-1.5deg) rotate(-.6deg)}}
@keyframes look{0%,100%{transform:translateX(0)}40%{transform:translateX(6px) rotate(1.5deg)}70%{transform:translateX(-4px) rotate(-1deg)}}
@keyframes stretch{0%{transform:scale(1,1)}35%{transform:scale(1.08,.9) translateY(10px)}70%{transform:scale(.96,1.06) translateY(-4px)}100%{transform:scale(1,1)}}
@keyframes perked{0%{transform:translateY(0)}40%{transform:translateY(-9px) scaleY(1.03)}100%{transform:translateY(0)}}
@keyframes rub{0%,100%{transform:translateX(0) rotate(0)}30%{transform:translateX(-8px) rotate(-3deg)}65%{transform:translateX(7px) rotate(3deg)}}
@keyframes squint{0%,100%{transform:scaleY(1)}50%{transform:scaleY(.96) translateY(3px)}}
@keyframes turn{0%,100%{transform:rotate(0)}50%{transform:rotate(4deg) translateX(4px)}}
@keyframes sleep{0%,100%{transform:scale(1,1) translateY(0)}50%{transform:scale(1.02,.99) translateY(3px)}}
/* 屋子摆设 */
#room{position:absolute;inset:58px 0 30px 0;z-index:2;pointer-events:none}
.room-item{position:absolute;font-size:9px;text-align:center;line-height:16px;width:18px;height:18px;border-radius:5px;
  background:rgba(30,36,44,.78);border:1px solid #6b5b45;color:#d8c9a8;pointer-events:auto;cursor:help}
.room-item:hover{background:#3a3327;color:#F0D49A;border-color:#E8B260}
.bed{left:16px;bottom:18px}.shelf{right:14px;top:20px}.plant{right:18px;bottom:22px}.shoes{left:18px;top:24px}
/* 顶栏 / 面板 / 底栏 */
.top{position:absolute;left:0;top:0;width:240px;height:38px;background:#0c1018;z-index:5;display:flex;align-items:center;
  justify-content:space-between;padding:0 10px;font-size:14px;white-space:nowrap}
.top .night{color:#ECE2D2;font-weight:700} .top .money{color:#E8B260;display:inline-block}
.top .energy{color:#96C8B2;font-size:12px;display:flex;align-items:center;gap:3px}
.top .energy i{display:inline-block;width:3px;height:10px;background:#3C4646;border-radius:1px}
.top .energy i.on{background:#96C8B2}
/* 交租目标条：常驻可见，钱有去处 */
.rentbar{position:absolute;left:0;top:38px;width:240px;height:20px;background:#1a2030;z-index:6;display:flex;align-items:center;
  gap:6px;padding:0 10px;font-size:10px;color:#C9BFAE;border-bottom:1px solid #303a48}
.rentbar .rl{white-space:nowrap;color:#D9C7A0}
.rentbar .rbar{flex:1;height:6px;background:#2A3240;border-radius:3px;overflow:hidden}
.rentbar .rbar i{display:block;height:100%;background:linear-gradient(90deg,#B98A3E,#E8B260);border-radius:3px;transition:width .4s}
.rentbar .rn{white-space:nowrap;color:#C9A86A}
.rentbar.ready .rn{color:#96C8B2} .rentbar.ready .rbar i{background:#8FBFAE}
.rentbar.urgent{background:#2a1f22} .rentbar.urgent .rn{color:#E39A8E} .rentbar.urgent .rl{color:#E39A8E}
.pulse{animation:pulse .45s ease-out}
@keyframes pulse{0%{transform:scale(1)}40%{transform:scale(1.28);color:#fff}100%{transform:scale(1)}}
.body{position:absolute;left:0;top:146px;width:240px;height:144px;padding:0 12px;z-index:5}
.panel{background:rgba(18,22,30,.95);border:1px solid #605646;border-left:4px solid #E8B260;border-radius:10px;
  padding:6px 11px;height:142px;overflow:hidden;box-shadow:0 -4px 14px rgba(0,0,0,.35)}
.panel.night{border-color:#C89646}
.panel h3{margin:0 0 4px;font-size:14px;color:#ECC88C}
.panel p{margin:0 0 3px;line-height:1.35}
.panel .scene{color:#DEDCCC;font-size:12px}
.panel .muted,.muted{color:#8E8A82;font-size:11px}
.panel .hint{color:#8E8A82;font-size:10px;margin-top:3px}
.panel .pool{color:#E8B260;font-size:12px;font-weight:700}
.choice{background:#202630;border:1px solid #5A5246;border-radius:6px;padding:2px 7px;margin:2px 0;display:flex;
  justify-content:space-between;align-items:center;min-height:22px;color:#C9A86A;cursor:pointer}
.choice b{font-size:12px;font-weight:600;flex:0 0 auto;white-space:nowrap}
.choice small{font-size:10px;color:#8E8A82;flex:1;text-align:right;line-height:1.3}
.choice.sel{border-color:#E8B260;background:#2B2A28;box-shadow:inset 0 0 0 1px rgba(232,178,96,.35)}
.choice.dim{opacity:.45}
.panel input{width:100%;background:#0E121A;border:1px solid #605646;border-radius:6px;color:#EFE4D0;padding:6px;font-size:12px;outline:none}
.fallback{color:#E8B260!important;font-size:11px} .due{color:#D9A0A8!important;font-size:11px}
.ledger{border:1px solid #5A5246;border-left:4px solid #8FBFAE;border-radius:7px;padding:5px 8px;margin:0 0 5px;background:#1B2A28}
.ledger.owed{border-left-color:#D98E7E;background:#2A1E20}
.ledger b{display:block;color:#ECC88C;font-size:11px;margin-bottom:2px}
.ledger.owed b{color:#E9A99C}
.ledger span{display:block;color:#C9C2B4;font-size:10px;line-height:1.45}
.hist{border-bottom:1px solid #333A44;padding:2px 0 4px;margin-bottom:3px;font-size:10px}
.hist b{display:block;color:#E8B260;font-size:10px} .hist span{display:block;color:#CFC9BC;line-height:1.3}
.hist em{display:block;color:#8FBFAE;font-style:normal;margin-top:1px}
.bottom{position:absolute;left:0;top:290px;width:240px;height:30px;background:#0c1018;z-index:6;display:flex;
  align-items:center;justify-content:space-around;color:#AAA498;font-size:12px}
.bottom span{cursor:pointer}.bottom span:hover{color:#E8B260}
.toast{position:absolute;left:20px;top:150px;width:200px;z-index:8;text-align:center;font-size:12px;color:#F4E6CC;
  background:rgba(20,24,32,.92);border:1px solid #C89646;border-radius:8px;padding:6px 8px;opacity:0;pointer-events:none;
  transition:opacity .25s,transform .25s;transform:translateY(6px)}
.toast.show{opacity:1;transform:translateY(0)}
/* 结局屏：盖住整屏，插画沿用母版裁切，不做新脸 */
.ending{display:none;position:absolute;inset:0;z-index:20;background:rgba(8,10,15,.9)}
.ending.show{display:block}
.ending .eart{position:absolute;left:0;top:26px;width:240px;height:150px;display:flex;align-items:flex-end;
  justify-content:center;padding-bottom:8px;font-size:11px;letter-spacing:1px;color:#9A8E7C}
.ending.kind-cat_left .eart{background:linear-gradient(180deg,transparent 40%,rgba(40,30,20,.5));color:#B4A48C}
.ending.kind-cat_left .cat.gone{opacity:0}
.ending.kind-moved_out .eart{color:#9C8D80}
.ending.kind-settled .eart{color:#C7B58C}
.ending .ecard{position:absolute;left:12px;top:158px;width:216px;background:rgba(18,22,30,.98);border:1px solid #6A5D49;
  border-left:4px solid #C89646;border-radius:10px;padding:10px 12px;color:#E6DCCB}
.ending.kind-cat_left .ecard,.ending.kind-moved_out .ecard{border-left-color:#B06A5E}
.ending .ecard h2{margin:0 0 6px;font-size:17px;color:#ECC88C}
.ending.kind-cat_left .ecard h2,.ending.kind-moved_out .ecard h2{color:#E5A79C}
.ending .estory{margin:0 0 7px;font-size:11.5px;line-height:1.6;color:#DEDCCC}
.ending .emeta{margin:0;font-size:10px;color:#8E8A82;border-top:1px solid #3A3A3A;padding-top:5px}
.ending .ebtns{position:absolute;left:0;top:290px;width:240px;height:30px;display:flex;justify-content:space-around;align-items:center;background:#0c1018}
.ending .ebtn{font-size:11px;color:#C9A86A;padding:4px 10px;border:1px solid #6A5D49;border-radius:6px;cursor:pointer}
.ending .ebtn:hover{background:#2A2A28}
.ending .ebtn.primary{color:#201A12;background:#E8B260;border-color:#E8B260;font-weight:700}
.side{width:330px;background:#fff;border:1px solid var(--line);border-radius:12px;padding:16px 18px;box-shadow:0 4px 14px rgba(20,20,20,.05)}
.side h2{margin:0 0 10px;font-size:16px}
.side .row{border-top:1px dashed var(--line);padding:9px 0}
.side .row b{display:block;color:#5B4324;font-size:12px;margin-bottom:4px}
.side ul{margin:0;padding-left:18px;font-size:12px;line-height:1.7}
#pending li{color:#8A5A10}
.good{color:#2E8B62;font-weight:700}.owe{color:#B5562E;font-weight:700}
.owe.urgent{color:#D6453A;animation:blinkwarn 1.1s ease-in-out infinite}
@keyframes blinkwarn{0%,100%{opacity:1}50%{opacity:.45}}
.warnline{color:#D98E7E!important;font-size:11px;background:rgba(120,40,35,.28);border-left:3px solid #D98E7E;padding:3px 6px;margin:0 0 4px!important;line-height:1.4}
.warnline.last{background:rgba(160,40,35,.4);font-weight:700}
.warnbox{margin-top:10px}
.wl{font-size:11px;color:#B93B2E;background:#FBEBE7;border-left:3px solid #C0473B;padding:4px 7px;margin:4px 0;line-height:1.5}
.wl.last{background:#F7DAD5;font-weight:700}
.tip{margin-top:14px;color:var(--muted);font-size:12px;line-height:1.8}
button{background:#E8B260;border:0;border-radius:6px;padding:6px 12px;cursor:pointer;color:#201A12;font-weight:700}
button:hover{background:#F2D3A0}
</style>
</head>
<body>
<div class="wrap">
<header>
  <h1>十八平米</h1>
  <div class="tag">M0 灰盒 · 养一只猫，把日子过下去 · 屏幕原始 240×320，显示放大 2 倍</div>
</header>
<div class="stage">
  <div class="frame">
    <div class="screen">
      <div id="room"></div>
      <div class="cat act-breathe" id="cat"><img id="catImg" src="__CAT_OPEN__" alt="猫"></div>
      <div class="top" id="top"></div>
      <div class="rentbar" id="rentbar"></div>
      <div class="toast" id="toast"></div>
      <div class="body" id="body"></div>
      <div class="bottom"><span id="btnLeft">◀ 选项</span><span id="btnOk">○ 确认</span><span id="btnRight">翻页 ▶</span></div>
      <div class="ending" id="ending"></div>
    </div>
  </div>
  <div class="side">
    <h2>这一夜留下什么</h2>
    <div id="warnBox"></div>
    <div class="row"><b>交租目标</b><div id="rentInfo" style="font-size:12px;line-height:1.6"></div></div>
    <div class="row"><b>猫的身体</b><div id="catWell" style="font-size:12px;line-height:1.6"></div></div>
    <div class="row"><b>屋里的东西（点屏幕上的图标看来历）</b><div id="roomList" style="font-size:12px;line-height:1.6"></div></div>
    <div class="row"><b>猫在做什么</b><div id="catline" style="font-size:12px"></div></div>
    <div class="row"><b>排队中的后果</b><ul id="pending"></ul></div>
    <div class="row"><b>关系网</b><div id="ties" style="font-size:12px"></div></div>
    <div class="row"><b>日记册</b><div id="diaryCount" style="font-size:12px"></div></div>
    <div class="row"><b>走出的方向</b><div id="path" style="font-size:12px"></div></div>
    <button id="reset">重开一局</button>
    <div class="tip">键盘 ← 选项 / Enter 确认 / → 翻页。<b>每天必须选一件活儿</b>，不选过不去；点猫可摸，回屋能花 ¥30 喂猫。<b>猫饿到 0 会走，欠租满 3 期要搬</b>——但都有预警和挽回（喂一口、交上租就清零）。交满 4 期房租算"站住了"，可接着过。结局不是打分，是这段日子走到了一个具体的去处。点「翻页 ▶」看账本。</div>
  </div>
</div>
</div>
<script>__LOGIC__</script>
<script>
window.SPM_ASSETS={open:"__CAT_OPEN__",blink:"__CAT_BLINK__"};
</script>
<script>__UI__</script>
<script>
window.addEventListener('DOMContentLoaded',function(){window.SPM_GRAYBOX_UI_V4(window.SPM,window.SPM_ASSETS);});
</script>
</body>
</html>
"""


def main():
    frames = {}
    for line in FRAMES.read_text(encoding="utf-8").strip().split("\n"):
        k, v = line.split("=", 1)
        frames[k] = v
    bg = BG.read_text(encoding="utf-8").strip()
    html = (HTML
            .replace("__BG__", bg)
            .replace("__CAT_OPEN__", frames["open"])
            .replace("__CAT_BLINK__", frames["blink"])
            .replace("__LOGIC__", LOGIC.read_text(encoding="utf-8"))
            .replace("__UI__", UI.read_text(encoding="utf-8")))
    OUT.write_text(html, encoding="utf-8")
    print("灰盒 v2:", OUT)
    print("大小: %.1f KB" % (OUT.stat().st_size / 1024))


if __name__ == "__main__":
    main()
