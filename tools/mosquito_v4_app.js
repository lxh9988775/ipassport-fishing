(() => {
  const MOSQ = __MOSQ_DATA__;
  const FRONT = __FRONT_DATA__;
  const cv = document.getElementById('cv'), ctx = cv.getContext('2d');
  const W = 360, H = 480, HUD = 33, BAR = 72, SCENE_B = H - BAR;
  const C = { ink:'#241F1A', inkDeep:'#1B1713', paper:'#F2E9D5', red:'#C5442F', mist:'#7A6E5C' };
  const ARM_Y = 372, BUMPS = [100,180,260];
  const ROUNDS = 5, MAX_BUMP = 3, MAX_BONUS = 3.2, TUT_STEPS = 2;
  const FONT = '"KaiTi","STKaiti","Kaiti SC","Songti SC","SimSun",serif';
  let seed = 20261225;
  const rnd = () => { seed = (seed*1664525+1013904223)>>>0; return seed/4294967296; };

  // 4 种蚊性，和 4 张童画蚊子一一对应
  const TYPES = [
    { key:'plain', name:'普通墨蚊', note:'最乖的一只，直来直去。' },
    { key:'fast',  name:'急飞蚊',   note:'某一步突然加速，墨线不会少。' },
    { key:'ghost', name:'虚影蚊',   note:'某一段墨线淡得几乎看不见。' },
    { key:'feint', name:'假动作蚊', note:'演示时多晃一下，墨痕不跟着晃。' }
  ];
  const RANKS = [ { min:30, name:'灭蚊宗师' }, { min:10, name:'执扇人' }, { min:0, name:'拍蚊学徒' } ];
  const rankOf = lv => RANKS.find(r => lv >= r.min);
  const nextRank = lv => { const i = RANKS.indexOf(rankOf(lv)); return i > 0 ? RANKS[i-1] : null; };

  const MOSQ_IMG = MOSQ.map(src => { const i = new Image(); i.src = src; return i; });
  const frontImg = new Image(); frontImg.src = FRONT;

  // ---------- 宣纸底（离屏一次） ----------
  const paper = document.createElement('canvas'); paper.width = W; paper.height = H;
  const pc = paper.getContext('2d');
  (function(){
    const pg = pc.createLinearGradient(0,0,40,H);
    pg.addColorStop(0,'#F7EFDC'); pg.addColorStop(.5,'#F2E8D0'); pg.addColorStop(1,'#ECDFC3');
    pc.fillStyle = pg; pc.fillRect(0,0,W,H);
    const blobs = [[64,96,130,'rgba(198,180,142,.20)'],[300,310,150,'rgba(184,172,140,.16)'],
      [150,420,140,'rgba(196,174,132,.14)'],[255,52,110,'rgba(170,178,164,.12)'],[28,286,90,'rgba(170,185,172,.10)']];
    for(const [x,y,r,c] of blobs){
      const g = pc.createRadialGradient(x,y,r*.12,x,y,r);
      g.addColorStop(0,c); g.addColorStop(1,'rgba(255,255,255,0)');
      pc.fillStyle = g; pc.fillRect(x-r,y-r,r*2,r*2);
    }
    for(let i=0;i<9000;i++){
      const x=rnd()*W, y=rnd()*H, a=0.025+rnd()*0.04;
      pc.fillStyle = rnd()>0.45 ? `rgba(110,88,52,${a})` : `rgba(255,252,242,${a*1.5})`;
      pc.fillRect(x,y,1+rnd()*1.6,1+rnd()*1.2);
    }
    for(let i=0;i<170;i++){
      pc.strokeStyle = `rgba(112,90,58,${0.03+rnd()*0.05})`; pc.lineWidth = 0.6+rnd()*0.6;
      const x=rnd()*W, y=rnd()*H; pc.beginPath(); pc.moveTo(x,y);
      pc.quadraticCurveTo(x+(rnd()-.5)*36, y+(rnd()-.5)*20, x+(rnd()-.5)*64, y+(rnd()-.5)*24); pc.stroke();
    }
    const vg = pc.createRadialGradient(W*.5,H*.45,120,W*.5,H*.5,330);
    vg.addColorStop(0,'rgba(0,0,0,0)'); vg.addColorStop(1,'rgba(120,92,46,.16)');
    pc.fillStyle = vg; pc.fillRect(0,0,W,H);
  })();

  // ---------- 音效：拍蚊 / 蚊叫 / 被叮 ----------
  let ac = null, mute = false, buzzNode = null;
  function audio(){
    if(!ac){ try{ ac = new (window.AudioContext||window.webkitAudioContext)(); }catch(e){} }
    if(ac && ac.state==='suspended') ac.resume().catch(()=>{});
    return ac;
  }
  function noiseBuf(a, dur){
    const n = Math.max(1, Math.floor(a.sampleRate*dur));
    const buf = a.createBuffer(1,n,a.sampleRate), d = buf.getChannelData(0);
    for(let i=0;i<n;i++) d[i] = Math.random()*2-1;
    return buf;
  }
  // 手掌「啪」+ 低频冲击 + 墨滴飞溅
  function sfxHit(){
    const a=audio(); if(!a||mute) return;
    const t0=a.currentTime;
    const src=a.createBufferSource(); src.buffer=noiseBuf(a,0.09);
    const f=a.createBiquadFilter(); f.type='bandpass'; f.frequency.value=2100; f.Q.value=0.75;
    const g=a.createGain(); g.gain.setValueAtTime(0.9,t0); g.gain.exponentialRampToValueAtTime(0.001,t0+0.065);
    src.connect(f); f.connect(g); g.connect(a.destination); src.start(t0); src.stop(t0+0.09);
    const o=a.createOscillator(), og=a.createGain();
    o.type='sine'; o.frequency.setValueAtTime(150,t0); o.frequency.exponentialRampToValueAtTime(52,t0+0.065);
    og.gain.setValueAtTime(0.45,t0); og.gain.exponentialRampToValueAtTime(0.001,t0+0.09);
    o.connect(og); og.connect(a.destination); o.start(t0); o.stop(t0+0.1);
    [[0.045,2600,0.16],[0.08,1900,0.12],[0.12,3100,0.09]].forEach(([dt,fr,amp])=>{
      const tt=t0+dt, d=a.createOscillator(), dg=a.createGain();
      d.type='sine'; d.frequency.setValueAtTime(fr,tt); d.frequency.exponentialRampToValueAtTime(fr*0.62,tt+0.022);
      dg.gain.setValueAtTime(0.001,tt); dg.gain.linearRampToValueAtTime(amp,tt+0.003);
      dg.gain.exponentialRampToValueAtTime(0.001,tt+0.026);
      d.connect(dg); dg.connect(a.destination); d.start(tt); d.stop(tt+0.03);
    });
  }
  // 蚊子叫：翅膀振翅嗡嗡，持续到停住
  function sfxBuzzStart(){
    const a=audio(); if(!a||mute||buzzNode) return;
    const t0=a.currentTime;
    const o1=a.createOscillator(), o2=a.createOscillator(), o3=a.createOscillator(), lfo=a.createOscillator();
    const g1=a.createGain(), g2=a.createGain(), g3=a.createGain(), lg=a.createGain(), am=a.createGain(), out=a.createGain();
    o1.type='sine'; o1.frequency.value=545;
    o2.type='sine'; o2.frequency.value=1090;
    o3.type='sine'; o3.frequency.value=1635;
    g1.gain.value=0.82; g2.gain.value=0.26; g3.gain.value=0.09;
    lfo.type='sine'; lfo.frequency.value=7;
    lg.gain.value=0.10; am.gain.value=0.88;
    out.gain.setValueAtTime(0.0001,t0); out.gain.linearRampToValueAtTime(0.055,t0+0.12);
    o1.connect(g1); g1.connect(am); o2.connect(g2); g2.connect(am); o3.connect(g3); g3.connect(am);
    lfo.connect(lg); lg.connect(am.gain);
    am.connect(out); out.connect(a.destination);
    o1.start(t0); o2.start(t0); o3.start(t0); lfo.start(t0);
    buzzNode={o1,o2,o3,lfo,out};
  }
  function sfxBuzzStop(){
    if(!buzzNode||!ac) return;
    const b=buzzNode; buzzNode=null;
    const t0=ac.currentTime;
    try{
      b.out.gain.cancelScheduledValues(t0);
      b.out.gain.setValueAtTime(Math.max(0.0001,b.out.gain.value),t0);
      b.out.gain.exponentialRampToValueAtTime(0.0001,t0+0.08);
      b.o1.stop(t0+0.1); b.o2.stop(t0+0.1); b.o3.stop(t0+0.1); b.lfo.stop(t0+0.1);
    }catch(e){}
  }
  // 被叮：上扬嗡声 + 尖「叮」
  function sfxBite(){
    const a=audio(); if(!a||mute) return;
    const t0=a.currentTime;
    const o=a.createOscillator(), g=a.createGain();
    o.type='sawtooth'; o.frequency.setValueAtTime(430,t0); o.frequency.exponentialRampToValueAtTime(680,t0+0.14);
    g.gain.setValueAtTime(0.001,t0); g.gain.linearRampToValueAtTime(0.055,t0+0.02);
    g.gain.exponentialRampToValueAtTime(0.001,t0+0.16);
    const lp=a.createBiquadFilter(); lp.type='lowpass'; lp.frequency.value=2400;
    o.connect(lp); lp.connect(g); g.connect(a.destination); o.start(t0); o.stop(t0+0.17);
    const tt=t0+0.12, p=a.createOscillator(), pg=a.createGain();
    p.type='sine'; p.frequency.setValueAtTime(1180,tt); p.frequency.exponentialRampToValueAtTime(920,tt+0.16);
    pg.gain.setValueAtTime(0.001,tt); pg.gain.linearRampToValueAtTime(0.22,tt+0.006);
    pg.gain.exponentialRampToValueAtTime(0.001,tt+0.18);
    p.connect(pg); pg.connect(a.destination); p.start(tt); p.stop(tt+0.19);
  }
  function sfxClear(){
    const a=audio(); if(!a||mute) return;
    [660,880].forEach((f,i)=>{
      const o=a.createOscillator(), g=a.createGain(), t=a.currentTime+i*0.11;
      o.type='sine'; o.frequency.value=f;
      g.gain.setValueAtTime(0.001,t); g.gain.linearRampToValueAtTime(0.08,t+0.015);
      g.gain.exponentialRampToValueAtTime(0.001,t+0.16);
      o.connect(g); g.connect(a.destination); o.start(t); o.stop(t+0.17);
    });
  }
  function sfxTurn(){
    const a=audio(); if(!a||mute) return;
    [523,659].forEach((f,i)=>{
      const o=a.createOscillator(), g=a.createGain(), t=a.currentTime+i*0.08;
      o.type='sine'; o.frequency.value=f;
      g.gain.setValueAtTime(0.001,t); g.gain.linearRampToValueAtTime(0.055,t+0.015);
      g.gain.exponentialRampToValueAtTime(0.001,t+0.14);
      o.connect(g); g.connect(a.destination); o.start(t); o.stop(t+0.15);
    });
  }
  // 续香：往上一挑的清脆双音
  function sfxBonus(){
    const a=audio(); if(!a||mute) return;
    [784,1046].forEach((f,i)=>{
      const o=a.createOscillator(), g=a.createGain(), t=a.currentTime+i*0.07;
      o.type='sine'; o.frequency.value=f;
      g.gain.setValueAtTime(0.001,t); g.gain.linearRampToValueAtTime(0.07,t+0.012);
      g.gain.exponentialRampToValueAtTime(0.001,t+0.22);
      o.connect(g); g.connect(a.destination); o.start(t); o.stop(t+0.24);
    });
  }

  // ---------- 存档（V4 新键，不碰 V3 旧档） ----------
  const LS = {
    get(k, d){ const v = localStorage.getItem('inkmos4_'+k); return v===null ? d : v; },
    set(k, v){ localStorage.setItem('inkmos4_'+k, String(v)); }
  };
  const store = {
    get best(){ return +LS.get('best',0); }, set best(v){ LS.set('best',v); },
    get bestLv(){ return +LS.get('bestLv',0); }, set bestLv(v){ LS.set('bestLv',v); },
    get kills(){ return +LS.get('kills',0); }, set kills(v){ LS.set('kills',v); },
    get types(){ return +LS.get('types',0); }, set types(v){ LS.set('types',v); },
    get tut(){ return LS.get('tut',0)==='1'; }, set tut(v){ LS.set('tut', v?1:0); }
  };

  let state='idle', level=1, combo=0, bumps=0, cursor=0, mosqIdx=Math.floor(rnd()*4);
  let mtype=0, fastStep=0, ghostStep=0, feintStep=0;
  let tut=false, bonus=0, fxBonus=null;
  let path=[], dirs=[], tStart=0, tAnswer=0, coilHold=0, bursts=[], bites=[], over=false;
  let lastActor=null, lastDurs=null;

  const roundsNow = () => tut ? TUT_STEPS : ROUNDS;
  const hasHint = () => tut || level<=3;
  const hard = () => !tut && level>=10;
  const night = () => !tut && level>=15;
  const answerSec = () => tut ? 0 : (night() ? 5.5 : (hard() ? 8.0 : Math.max(12, 24-(level-1)*1.5)));
  const coilTotal = () => answerSec() + bonus;
  const stepMs = () => Math.max(420, 900-(level-1)*45);

  // 每一步的飞行时长（急飞蚊在某一步缩到 0.42 倍）
  function stepDur(){
    const n = roundsNow(), base = stepMs(), arr = [];
    for(let i=0;i<n;i++) arr.push(base * ((!tut && mtype===1 && i===fastStep) ? 0.42 : 1));
    return arr;
  }

  function genPath(){
    const n = roundsNow();
    const pts=[{x:40,y:205}];
    let y=205;
    for(let i=0;i<n;i++){
      let dy=(rnd()<0.5?-1:1)*(46+rnd()*22);
      let ny=y+dy;
      if(ny<100){ ny=y+50; dy=Math.abs(dy); }
      if(ny>310){ ny=y-50; dy=-Math.abs(dy); }
      pts.push({x:40+(i+1)*52, y:ny});
      y=ny;
    }
    const ds=[];
    for(let i=1;i<pts.length;i++){ pts[i].dir = pts[i].y>pts[i-1].y?1:-1; ds.push(pts[i].dir); }
    return {pts, dirs:ds};
  }

  // 蚊谱卡片
  const gal = document.getElementById('gallery');
  MOSQ_IMG.forEach((img,i)=>{
    const card=document.createElement('div'); card.className='card';
    const im=document.createElement('img'); im.src=img.src; im.alt=TYPES[i].name;
    const nm=document.createElement('span'); nm.textContent=TYPES[i].name;
    const nt=document.createElement('small'); nt.textContent=TYPES[i].note;
    card.appendChild(im); card.appendChild(nm); card.appendChild(nt);
    card.addEventListener('click',()=>{ mosqIdx=i; syncUI(); });
    gal.appendChild(card);
  });
  function syncMosq(){
    const got = store.types;
    [...gal.children].forEach((e,i)=>{
      const g = (got>>i)&1;
      e.classList.toggle('on', i===mosqIdx);
      e.classList.toggle('got', !!g);
      e.children[0].style.visibility = (g || i===mosqIdx) ? 'visible' : 'hidden';
      e.children[1].textContent = (g || i===mosqIdx) ? TYPES[i].name : '？？？';
      e.children[2].textContent = g ? TYPES[i].note : '还没遇见它';
    });
    document.getElementById('sType').textContent = TYPES[mtype].name;
    document.getElementById('sMosq').textContent = TYPES[mtype].name + ' · ' + TYPES[mtype].note;
    document.getElementById('sTypes').textContent = [0,1,2,3].filter(i=>(got>>i)&1).length + ' / 4';
  }

  function beginLevel(){
    const g=genPath(); path=g.pts; dirs=g.dirs; cursor=0; bursts=[]; bonus=0; fxBonus=null;
    if(tut){ mtype=0; }
    else {
      mtype=mosqIdx;
      store.types = store.types | (1<<mtype);
      if(level > store.bestLv) store.bestLv = level;
    }
    const n=roundsNow();
    fastStep=Math.floor(rnd()*n); ghostStep=Math.floor(rnd()*n); feintStep=Math.floor(rnd()*n);
    lastActor=null;
    state='show'; tStart=performance.now(); coilHold=0; syncUI(); sfxBuzzStart();
  }
  function restart(){ level=1; combo=0; bumps=0; over=false; tut=false; bursts=[]; bites=[]; bonus=0; fxBonus=null; state='idle'; sfxBuzzStop(); syncUI(); }
  function start(){ restart(); if(!store.tut){ startTutorial(); return; } beginLevel(); }
  function startTutorial(){
    level=1; combo=0; bumps=0; over=false; tut=true; bursts=[]; bites=[]; bonus=0; fxBonus=null;
    seed=20261225;
    beginLevel();
  }
  function jump(lv){ tut=false; level=lv; combo=0; bumps=0; over=false; beginLevel(); }
  function toggleBoard(){
    if(state==='idle'){ state='board'; sfxBuzzStop(); syncUI(); }
    else if(state==='board'){ state='idle'; syncUI(); }
  }
  function syncUI(){
    syncMosq();
    const badge = tut ? '教学' : (hasHint()?'有提示':(night()?'夜战':(hard()?'时隐时现':'看轨迹')));
    document.getElementById('sLv').innerHTML = (tut ? '试拍' : `第 ${level} 关`) +
      ` <span class="pill ${(tut||hasHint())?'h':'n'}">${badge}</span>`;
    document.getElementById('sStep').textContent = `${cursor}/${roundsNow()} 轮`;
    document.getElementById('sCombo').textContent = `${combo} / ${Math.max(store.best,combo)}`;
    document.getElementById('sCoil').textContent = tut ? '不计时' : `${answerSec()}s` + (bonus>0 ? ` +${bonus.toFixed(1)}s` : '');
    document.getElementById('sBump').textContent = `${bumps} / ${MAX_BUMP}`;
  }

  function coilProgress(now){
    if(tut) return 0;
    if(state==='idle'||state==='show'||state==='board') return 0;
    if(state==='over') return 1;
    if(state!=='input') return coilHold;
    const total=coilTotal();
    if(total<=0) return 0;
    return Math.max(0, Math.min(1, (now-tAnswer)/1000/total));
  }
  function inkBurst(x,y){
    const drops=[];
    for(let i=0;i<20;i++){
      const a=rnd()*Math.PI*2, sp=62+rnd()*200;
      drops.push({x,y,vx:Math.cos(a)*sp,vy:Math.sin(a)*sp-18,r:1.6+rnd()*5.4,op:0.55+rnd()*0.4,red:rnd()<0.22});
    }
    bursts.push({x,y,t:performance.now(),drops});
  }
  function triggerBite(){
    const bx=BUMPS[Math.min(bumps,MAX_BUMP-1)];
    const cur=path[roundsNow()];
    const bt={x0:cur.x, y0:cur.y, tx:bx, ty:ARM_Y-2, t:performance.now(), landed:false, idx:bumps};
    bites.push(bt);
    coilHold=coilProgress(performance.now());
    state='bite'; tStart=performance.now(); sfxBuzzStop(); syncUI();
    setTimeout(()=>{
      if(bt.landed) return;
      bt.landed=true;
      if(bumps>=MAX_BUMP){ over=true; coilHold=1; state='over'; sfxBuzzStop(); }
      else state='misswait';
      syncUI();
      setTimeout(()=>{ if(!over && state==='misswait') beginLevel(); },480);
    },380);
  }
  function grantBonus(){
    if(tut) return;
    if(combo<=0 || combo%3!==0) return;
    const tier=Math.floor(combo/3);
    let g=Math.min(1.6, 0.8+0.2*(tier-1));
    if(bonus+g > MAX_BONUS) g = Math.max(0, MAX_BONUS-bonus);
    if(g<=0.001) return;
    bonus += g;
    fxBonus={ t:performance.now(), txt:'续香 +'+g.toFixed(1)+'s' };
    sfxBonus();
  }
  function input(d){
    if(state==='idle'||over){ start(); return; }
    if(state!=='input') return;
    const want=dirs[cursor];
    if(d===want){
      cursor++;
      if(tut){
        if(cursor>=roundsNow()){
          cursor=roundsNow();
          inkBurst(path[roundsNow()].x, path[roundsNow()].y);
          sfxHit();
          coilHold=0; state='clear'; tStart=performance.now(); syncUI();
          store.tut=1;
          setTimeout(()=>{ if(state==='clear' && tut){ tut=false; level=1; combo=0; bumps=0; beginLevel(); } },1300);
        } else {
          tStart=performance.now(); syncUI();
        }
        return;
      }
      combo++; if(combo>store.best) store.best=combo;
      if(cursor>=roundsNow()){
        inkBurst(path[roundsNow()].x, path[roundsNow()].y);
        sfxHit(); sfxClear();
        store.kills = store.kills + 1;
        coilHold=coilProgress(performance.now());
        state='clear'; tStart=performance.now();
        const nxtLevel=level+1;
        setTimeout(()=>{ if(!over && state==='clear'){ level=nxtLevel; beginLevel(); } },820);
      } else {
        grantBonus();
        tStart=performance.now();
      }
    } else {
      if(tut){
        combo=0; sfxBite(); state='retry'; tStart=performance.now(); syncUI();
        setTimeout(()=>{ if(state==='retry'){ beginLevel(); } },900);
        return;
      }
      combo=0; bumps++; sfxBite(); triggerBite();
    }
    syncUI();
  }
  function ok(){
    if(state==='idle'||over){ start(); return; }
    if(state==='board'){ state='idle'; syncUI(); return; }
  }

  // ---------- 画：小蚊子 ----------
  function drawFly(x,y,flipX,alpha,w,tilt,idx){
    const im = MOSQ_IMG[idx===undefined?mtype:idx];
    if(!im.complete || !im.naturalWidth) return;
    const h = w*im.naturalHeight/im.naturalWidth;
    ctx.save(); ctx.globalAlpha=alpha; ctx.translate(x,y);
    ctx.rotate(tilt||0); ctx.scale(flipX,1);
    ctx.drawImage(im,-w/2,-h/2,w,h); ctx.restore();
  }
  function drawFront(x,y,alpha,w,flipX){
    if(!frontImg.complete || !frontImg.naturalWidth) return;
    const h = w*frontImg.naturalHeight/frontImg.naturalWidth;
    ctx.save(); ctx.globalAlpha=alpha; ctx.translate(x,y); ctx.scale(flipX||1,1);
    ctx.drawImage(frontImg,-w/2,-h/2,w,h); ctx.restore();
  }

  // ---------- 画：轨迹（淡墨细线；虚影蚊某一段淡到几乎看不见） ----------
  function drawTrail(pts, upto, alpha, from, fadeEarly, ghostIdx){
    if(pts.length<2 || upto<1) return;
    upto = Math.min(upto, pts.length-1);
    const st = Math.max(1, from||1);
    if(st>upto) return;
    ctx.save(); ctx.lineCap='round'; ctx.lineJoin='round';
    for(let i=st;i<=upto;i++){
      const g = (i===ghostIdx) ? 0.16 : 1;
      const a=pts[i-1], b=pts[i];
      const seg = fadeEarly ? 0.30 + 0.70*(i-st)/Math.max(1,upto-st) : 1;
      const mx=(a.x+b.x)/2, my=(a.y+b.y)/2 + ((i%2)?-7:7);
      ctx.strokeStyle=`rgba(48,42,36,${alpha*seg*g*0.52})`; ctx.lineWidth=2.5;
      ctx.beginPath(); ctx.moveTo(a.x,a.y); ctx.quadraticCurveTo(mx,my,b.x,b.y); ctx.stroke();
      ctx.strokeStyle=`rgba(48,42,36,${alpha*seg*g*0.18})`; ctx.lineWidth=1.1;
      ctx.beginPath(); ctx.moveTo(a.x+1.5,a.y+2.5); ctx.quadraticCurveTo(mx+2,my+3,b.x-1,b.y+3); ctx.stroke();
    }
    ctx.restore();
  }

  // ---------- 画：提示箭头（手绘墨箭） ----------
  function drawNode(x,y,dir,alpha){
    ctx.save(); ctx.globalAlpha=alpha; ctx.strokeStyle=C.ink; ctx.lineCap='round'; ctx.lineJoin='round';
    const s = dir<0 ? -1 : 1;      // -1 上  +1 下
    ctx.lineWidth=2.6;
    ctx.beginPath(); ctx.moveTo(x+0.6, y - s*10); ctx.quadraticCurveTo(x-1.4, y, x+0.4, y + s*10); ctx.stroke();
    ctx.lineWidth=2.4;
    ctx.beginPath(); ctx.moveTo(x-5.4, y + s*5); ctx.lineTo(x+0.4, y + s*11); ctx.lineTo(x+6.2, y + s*4.6); ctx.stroke();
    ctx.restore();
  }

  // ---------- 画：拍中墨滴炸开 ----------
  function drawBurst(b,now){
    const age=(now-b.t)/1000; if(age<0||age>0.85) return;
    const p=age/0.85;
    ctx.save();
    const rg=ctx.createRadialGradient(b.x,b.y,1,b.x,b.y,14+p*42);
    rg.addColorStop(0,`rgba(27,23,19,${0.62*(1-p)})`);
    rg.addColorStop(0.55,`rgba(27,23,19,${0.28*(1-p)})`);
    rg.addColorStop(1,'rgba(27,23,19,0)');
    ctx.fillStyle=rg; ctx.beginPath(); ctx.arc(b.x,b.y,14+p*42,0,Math.PI*2); ctx.fill();
    ctx.strokeStyle=`rgba(27,23,19,${0.32*(1-p)})`; ctx.lineWidth=1.4; ctx.lineCap='round';
    for(let i=0;i<7;i++){
      const a=i/7*Math.PI*2+0.4, r1=7+p*14, r2=13+p*38;
      ctx.beginPath(); ctx.moveTo(b.x+Math.cos(a)*r1, b.y+Math.sin(a)*r1);
      ctx.lineTo(b.x+Math.cos(a)*r2, b.y+Math.sin(a)*r2); ctx.stroke();
    }
    for(const d of b.drops){
      const px=d.x+d.vx*age, py=d.y+d.vy*age+120*age*age;
      const ang=Math.atan2(d.vy+240*age, d.vx);
      ctx.globalAlpha=d.op*(1-p*0.92);
      ctx.fillStyle = d.red ? 'rgba(197,68,47,.92)' : 'rgba(27,23,19,.92)';
      ctx.beginPath(); ctx.ellipse(px,py,d.r*(1+p*0.5)*(1-p*0.35), d.r*1.28*(1-p*0.35), ang, 0, Math.PI*2); ctx.fill();
    }
    ctx.restore();
  }

  // ---------- 画：手背线条 + 朱红疙瘩 ----------
  function drawArm(){
    ctx.save();
    ctx.strokeStyle='rgba(60,50,40,.30)'; ctx.lineWidth=2; ctx.lineCap='round';
    ctx.beginPath(); ctx.moveTo(42,ARM_Y+11); ctx.quadraticCurveTo(180,ARM_Y-5,318,ARM_Y+11); ctx.stroke();
    ctx.strokeStyle='rgba(60,50,40,.12)'; ctx.lineWidth=1.1;
    ctx.beginPath(); ctx.moveTo(48,ARM_Y+17); ctx.quadraticCurveTo(180,ARM_Y+3,312,ARM_Y+17); ctx.stroke();
    BUMPS.forEach(x=>{
      ctx.strokeStyle='rgba(60,50,40,.15)'; ctx.lineWidth=1; ctx.setLineDash([3,4]);
      ctx.beginPath(); ctx.arc(x,ARM_Y-2,7,0,Math.PI*2); ctx.stroke(); ctx.setLineDash([]);
    });
    ctx.restore();
  }
  function drawBump(x,y,now){
    ctx.save();
    const g=ctx.createRadialGradient(x,y,1,x,y,15);
    g.addColorStop(0,'rgba(197,68,47,.32)'); g.addColorStop(1,'rgba(197,68,47,0)');
    ctx.fillStyle=g; ctx.beginPath(); ctx.arc(x,y,15,0,Math.PI*2); ctx.fill();
    ctx.fillStyle=C.red; ctx.beginPath(); ctx.ellipse(x,y,5.2,4.8,0.2,0,Math.PI*2); ctx.fill();
    ctx.fillStyle='rgba(255,236,224,.55)'; ctx.beginPath(); ctx.arc(x-1.6,y-1.7,1.5,0,Math.PI*2); ctx.fill();
    ctx.restore();
  }

  // ---------- 装饰：盘香 / 题字印章 ----------
  function drawCoil(cx,cy,R,turns,alpha,now){
    const prog = coilProgress(now);
    const N=360, pts=[];
    for(let i=0;i<=N;i++){
      const t=i/N;
      const ang=Math.PI*0.75 + t*Math.PI*2*turns;
      const rr=R*(0.10+0.90*t);
      const wob=0.65*Math.sin(t*37)+0.35*Math.cos(t*23);
      pts.push([cx+Math.cos(ang)*(rr+wob), cy+Math.sin(ang)*(rr+wob)*0.86]);
    }
    const burnIdx = Math.floor(N*(1-prog));
    ctx.save(); ctx.globalAlpha=alpha;
    ctx.lineCap='round'; ctx.lineJoin='round';
    if(burnIdx<N){
      ctx.strokeStyle='rgba(90,80,70,.20)'; ctx.lineWidth=1.2; ctx.setLineDash([1.5,3.5]);
      ctx.beginPath();
      for(let i=burnIdx;i<=N;i++) i===burnIdx?ctx.moveTo(pts[i][0],pts[i][1]):ctx.lineTo(pts[i][0],pts[i][1]);
      ctx.stroke(); ctx.setLineDash([]);
    }
    if(burnIdx>0){
      ctx.strokeStyle='rgba(48,42,36,.72)'; ctx.lineWidth=2.1;
      ctx.beginPath();
      for(let i=0;i<=burnIdx;i++) i?ctx.lineTo(pts[i][0],pts[i][1]):ctx.moveTo(pts[i][0],pts[i][1]);
      ctx.stroke();
      ctx.strokeStyle='rgba(48,42,36,.20)'; ctx.lineWidth=0.9;
      ctx.beginPath();
      for(let i=0;i<=burnIdx;i++) i?ctx.lineTo(pts[i][0]+0.9,pts[i][1]+0.7):ctx.moveTo(pts[i][0]+0.9,pts[i][1]+0.7);
      ctx.stroke();
    }
    if(prog<0.999){
      const e=pts[Math.max(0,Math.min(N,burnIdx))];
      const urgent=prog>0.75, pulse=0.72+0.28*Math.sin((now||0)/(urgent?170:380));
      const hr=urgent?11:8;
      const hg=ctx.createRadialGradient(e[0],e[1],0.5,e[0],e[1],hr);
      hg.addColorStop(0,`rgba(197,68,47,${0.48*pulse})`); hg.addColorStop(1,'rgba(197,68,47,0)');
      ctx.fillStyle=hg; ctx.beginPath(); ctx.arc(e[0],e[1],hr,0,Math.PI*2); ctx.fill();
      ctx.fillStyle=C.red; ctx.beginPath(); ctx.arc(e[0],e[1],urgent?3.0:2.4,0,Math.PI*2); ctx.fill();
      const sw=Math.sin((now||0)/(urgent?420:900))*5;
      ctx.strokeStyle=`rgba(90,80,70,${urgent?0.32:0.24})`; ctx.lineWidth=1;
      ctx.beginPath(); ctx.moveTo(e[0],e[1]-3);
      ctx.bezierCurveTo(e[0]+6+sw,e[1]-16, e[0]-8+sw,e[1]-28, e[0]+3+sw*1.4,e[1]-48);
      ctx.stroke();
      ctx.strokeStyle='rgba(90,80,70,.12)'; ctx.lineWidth=0.8;
      ctx.beginPath(); ctx.moveTo(e[0]+2,e[1]-3);
      ctx.bezierCurveTo(e[0]-4-sw,e[1]-14, e[0]+9-sw,e[1]-26, e[0]-2-sw,e[1]-38);
      ctx.stroke();
    }
    ctx.restore();
  }
  function drawSealText(x,y,size,text,alpha){
    ctx.save(); ctx.globalAlpha=alpha; ctx.translate(x,y);
    const r=size*0.14; ctx.fillStyle=C.red; ctx.beginPath();
    ctx.roundRect(-size/2,-size/2,size,size,r); ctx.fill();
    ctx.strokeStyle='rgba(255,246,228,.85)'; ctx.lineWidth=1.2;
    ctx.beginPath(); ctx.roundRect(-size/2+2.4,-size/2+2.4,size-4.8,size-4.8,r*0.6); ctx.stroke();
    ctx.fillStyle='#FFF3DE'; ctx.textAlign='center'; ctx.textBaseline='middle';
    if(text.length===1){ ctx.font=`${Math.round(size*0.6)}px ${FONT}`; ctx.fillText(text,0,size*0.04); }
    else { ctx.font=`${Math.round(size*0.36)}px ${FONT}`; ctx.fillText(text[0],0,-size*0.19); ctx.fillText(text[1],0,size*0.21); }
    ctx.restore();
  }
  function drawSeal(x,y,size,alpha){ drawSealText(x,y,size,'啪',alpha); }
  function drawVerse(x,y,text,size,alpha){
    ctx.save(); ctx.globalAlpha=alpha; ctx.fillStyle=C.inkDeep;
    ctx.font=`${size}px ${FONT}`; ctx.textAlign='center'; ctx.textBaseline='middle';
    for(let i=0;i<text.length;i++) ctx.fillText(text[i], x, y+i*size*1.08);
    ctx.restore();
  }
  function drawDecor(alpha, now, coilAlpha){
    drawVerse(332, 82, '墨影留痕', 19, alpha);
    drawSeal(332, 178, 22, alpha);
    drawCoil(296, 336, 34, 3.0, coilAlpha===undefined?alpha:coilAlpha, now);
    if(fxBonus){
      const a=(now-fxBonus.t)/1000;
      if(a<0.95){
        ctx.save(); ctx.globalAlpha=Math.max(0,Math.min(1,(1-a)*1.5));
        ctx.fillStyle=C.red; ctx.font=`bold 15px ${FONT}`; ctx.textAlign='center'; ctx.textBaseline='middle';
        ctx.fillText(fxBonus.txt, 296, 288 - a*16);
        ctx.restore();
      }
    }
  }

  // ---------- HUD 与底栏 ----------
  function drawHUD(now){
    ctx.save();
    ctx.fillStyle='rgba(233,221,194,.92)'; ctx.fillRect(0,0,W,HUD);
    ctx.strokeStyle='rgba(36,31,26,.55)'; ctx.lineWidth=1.4;
    ctx.beginPath(); ctx.moveTo(6,HUD+1); ctx.lineTo(W-6,HUD+1); ctx.stroke();
    ctx.font=`14px ${FONT}`; ctx.textBaseline='middle'; ctx.textAlign='left';
    ctx.fillStyle=C.ink; ctx.fillText(tut?'试拍':`第 ${level} 关`, 12, HUD/2+1);
    const badge = tut ? '教学' : (hasHint()?'有提示':(night()?'夜战':(hard()?'时隐时现':'看轨迹')));
    ctx.fillStyle=(tut||hasHint())?'#4B6B33':C.red; ctx.font=`13px ${FONT}`;
    ctx.fillText(badge, 78, HUD/2+1);
    for(let i=0;i<MAX_BUMP;i++){
      const x=W-122+i*14, y=HUD/2+1;
      if(i<bumps){ ctx.fillStyle=C.red; ctx.beginPath(); ctx.arc(x,y,4,0,Math.PI*2); ctx.fill(); }
      else { ctx.strokeStyle='rgba(36,31,26,.45)'; ctx.lineWidth=1.2; ctx.beginPath(); ctx.arc(x,y,3.4,0,Math.PI*2); ctx.stroke(); }
    }
    ctx.textAlign='right'; ctx.fillStyle=C.ink; ctx.font=`13px ${FONT}`;
    ctx.fillText(`连击 ${combo}`, W-10, HUD/2+1);
    ctx.restore();
    // 底栏
    ctx.save();
    ctx.fillStyle='rgba(233,221,194,.9)'; ctx.fillRect(0,SCENE_B,W,BAR);
    ctx.strokeStyle='rgba(36,31,26,.5)'; ctx.lineWidth=1.4;
    ctx.beginPath(); ctx.moveTo(6,SCENE_B); ctx.lineTo(W-6,SCENE_B); ctx.stroke();
    ctx.textAlign='center'; ctx.textBaseline='middle';
    ctx.font=`16px ${FONT}`;
    const total=coilTotal();
    const left=Math.max(0, total-(now-tAnswer)/1000);
    const DEFSUB='↑ 上    ↓ 下    香尽前按完 5 下';
    let msg='按 OK 开始', sub=DEFSUB;
    if(state==='show'){
      if(tut){ msg='试拍 · 看它怎么飞'; sub='箭头会先亮一下 · 记住方向'; }
      else {
        msg = hasHint()?'看它怎么飞 · 记住箭头':(hard()?'看它怎么飞 · 墨线会时隐时现':'看它怎么飞 · 记住墨线');
        sub = TYPES[mtype].name + ' · 飞完点香再打爆';
      }
    }
    else if(state==='input'){
      if(tut){
        msg = cursor===0 ? '现在按 ↑ / ↓' : '再按一下 · 最后一下才拍爆';
        sub = '试拍不计时 · 跟着箭头按';
      } else {
        msg=`香还剩 ${left.toFixed(1)} 秒 · 按 ↑ / ↓`;
      }
    }
    else if(state==='bite') msg='没拍中 · 叮了一个小红疙瘩';
    else if(state==='misswait') msg='起了一个小红疙瘩 · 重看这一关';
    else if(state==='retry') msg='按错没关系 · 再看一遍';
    else if(state==='clear'){
      if(tut){ msg='教学完成 · 正式开打'; sub='每关 5 轮 · 3 滴血 · 盘香倒计时'; }
      else msg='五轮全中 · 下一关';
    }
    else if(state==='over') msg='香尽被叮满 · 按 OK 重来';
    const urgent = state==='input' && !tut && left<2;
    ctx.fillStyle=(state==='bite'||state==='misswait'||state==='retry'||state==='over'||urgent)?C.red:C.ink;
    ctx.fillText(msg, W/2, SCENE_B+25);
    ctx.font=`11px ${FONT}`; ctx.fillStyle='rgba(90,80,66,.75)';
    ctx.fillText(sub, W/2, SCENE_B+51);
    if(state==='input' && !tut){
      const x0=26, x1=W-26, y=SCENE_B+BAR-8;
      ctx.fillStyle='rgba(36,31,26,.14)'; ctx.fillRect(x0,y,x1-x0,3);
      ctx.fillStyle=left<2?C.red:C.ink; ctx.fillRect(x0,y,(x1-x0)*(left/Math.max(0.01,total)),3);
    }
    ctx.restore();
  }

  // ---------- 封面 / 结束 / 挑战榜 ----------
  function drawCover(now){
    ctx.drawImage(paper,0,0);
    drawDecor(1, now);
    ctx.save(); ctx.textAlign='center'; ctx.textBaseline='middle';
    ctx.fillStyle=C.inkDeep; ctx.font=`42px 'STXingkai','华文行楷',${FONT}`; ctx.fillText('别让蚊子', 228, 65);
    ctx.font=`32px 'STXingkai','华文行楷',${FONT}`; ctx.fillText('活到第', 97, 126);
    ctx.fillStyle='#c5442f'; ctx.font=`36px 'STXingkai','华文行楷',${FONT}`; ctx.fillText('100', 200, 126);
    ctx.fillStyle='#1b1713'; ctx.font=`32px 'STXingkai','华文行楷',${FONT}`; ctx.fillText('关', 255, 126);
    ctx.fillStyle=C.mist; ctx.font=`12px ${FONT}`; ctx.fillText('飞完留下墨线 · 香尽前拍死蚊子', 228, 180);
    ctx.restore();
    const demo=[{x:92,y:302},{x:134,y:266},{x:176,y:292},{x:212,y:246}];
    drawTrail(demo, 3, 0.9);
    drawFront(52, 398, 1, 46, 1);
    drawBump(84, 412, now);
    drawFly(228, 236, -1, 1, 74, -0.16);
    ctx.save(); ctx.textAlign='center'; ctx.textBaseline='middle';
    ctx.fillStyle=`rgba(197,68,47,${0.62+0.38*Math.sin(now/480)})`; ctx.font=`19px ${FONT}`;
    ctx.fillText('按 OK / 空格 开始', W/2, 428);
    const lvTxt = store.bestLv>0 ? `最高第 ${store.bestLv} 关` : '尚未开局';
    ctx.font=`11.5px ${FONT}`; ctx.fillStyle='rgba(90,80,66,.8)';
    ctx.fillText(`段位 ${rankOf(store.bestLv).name} · ${lvTxt} · 最高连击 ${store.best}`, W/2, 454);
    ctx.textAlign='left'; ctx.font=`11px ${FONT}`; ctx.fillStyle='rgba(90,80,66,.62)';
    ctx.fillText('B 挑战榜', 14, 430);
    ctx.restore();
  }
  function drawOver(now){
    ctx.drawImage(paper,0,0);
    drawDecor(0.45, now, 0.6);
    ctx.save(); ctx.textAlign='center'; ctx.textBaseline='middle';
    ctx.fillStyle=C.red; ctx.font=`34px ${FONT}`; ctx.fillText('被叮满啦', W/2, 112);
    ctx.fillStyle=C.ink; ctx.font=`14px ${FONT}`;
    ctx.fillText(`抵达第 ${level} 关 · 最高连击 ${store.best}`, W/2, 150);
    ctx.fillStyle=C.mist; ctx.font=`13px ${FONT}`;
    ctx.fillText(`段位 ${rankOf(store.bestLv).name} · 累计拍死 ${store.kills} 只`, W/2, 174);
    drawArm();
    BUMPS.forEach(x=>drawBump(x, ARM_Y-2, now));
    ctx.fillStyle=C.ink; ctx.font=`19px ${FONT}`;
    ctx.fillText('按 OK 再来一局', W/2, 448);
    ctx.restore();
  }
  function drawBoard(now){
    ctx.drawImage(paper,0,0);
    drawDecor(0.16, now, 0.30);
    const r = rankOf(store.bestLv), nx = nextRank(store.bestLv);
    ctx.save(); ctx.textAlign='center'; ctx.textBaseline='middle';
    ctx.fillStyle=C.inkDeep; ctx.font=`32px 'STXingkai','华文行楷',${FONT}`;
    ctx.fillText('挑战榜', W/2, 42);
    ctx.fillStyle=C.red; ctx.font=`25px ${FONT}`; ctx.fillText(r.name, W/2, 84);
    ctx.fillStyle=C.mist; ctx.font=`12px ${FONT}`;
    ctx.fillText(nx ? `距「${nx.name}」还差 ${Math.max(0,nx.min-store.bestLv)} 关` : '已到最高段位', W/2, 110);
    const got = [0,1,2,3].filter(i=>(store.types>>i)&1).length;
    const rows = [
      ['最高关卡', store.bestLv>0 ? `第 ${store.bestLv} 关` : '尚未开局'],
      ['最高连击', `${store.best} 连`],
      ['累计拍死', `${store.kills} 只`],
      ['百蚊挑战', store.kills>=100 ? '已达成' : `${store.kills} / 100`],
      ['蚊谱收录', `${got} / 4`]
    ];
    const y0=150, dy=34;
    rows.forEach(([k,v],i)=>{
      const y=y0+i*dy;
      ctx.fillStyle='rgba(122,110,92,.9)'; ctx.font=`14px ${FONT}`; ctx.textAlign='left'; ctx.fillText(k, 52, y);
      ctx.fillStyle=C.ink; ctx.font=`15px ${FONT}`; ctx.textAlign='right'; ctx.fillText(v, 308, y);
      ctx.strokeStyle='rgba(60,50,40,.16)'; ctx.lineWidth=1;
      ctx.beginPath(); ctx.moveTo(52,y+16); ctx.lineTo(308,y+16); ctx.stroke();
    });
    if(store.kills>=100) drawSealText(306, 56, 36, '百蚊', 1);
    ctx.textAlign='center'; ctx.fillStyle='rgba(90,80,66,.8)'; ctx.font=`13px ${FONT}`;
    ctx.fillText('按 OK 或 B 返回封面', W/2, 448);
    ctx.restore();
  }

  // ---------- 主场景 ----------
  function drawScene(now){
    ctx.drawImage(paper,0,0);
    drawDecor(0.20, now, 0.88);
    drawArm();
    const n=roundsNow();
    const durs=stepDur(), cum=[]; let total=0;
    for(const d of durs){ total+=d; cum.push(total); }
    lastDurs=durs;
    const since=now-tStart;
    let trailAlpha=0, nodeAlpha=0, actorIdx=n, actorAlpha=1, trailFrom=1, trailFade=false, trailUpto=n;
    let ax=0, ay=0, atilt=0, hasActorPos=false;
    const ghostSeg = (!tut && mtype===2) ? ghostStep+1 : -1;

    if(state==='show'){
      if(since<total){
        let done=0; while(done<n && cum[done]<=since) done++;
        actorIdx=Math.min(n, done+1);
        trailUpto=actorIdx;
        if(!tut && mtype===3 && done===feintStep){
          const k=feintStep, t0=(k===0?0:cum[k-1]), tt=Math.max(0,Math.min(1,(since-t0)/durs[k]));
          const a=path[k], b=path[k+1], d=dirs[k];
          const fx=a.x+14, fy=a.y - d*30;
          if(tt<0.58){
            trailUpto=k;
            const u=tt/0.58, e=u*u*(3-2*u);
            ax=a.x+(fx-a.x)*e; ay=a.y+(fy-a.y)*e; atilt=d*0.55;
          } else {
            trailUpto=k+1;
            const u=(tt-0.58)/0.42, e=u*u*(3-2*u);
            ax=fx+(b.x-fx)*e; ay=fy+(b.y-fy)*e; atilt=-d*0.30*(1-u);
          }
          hasActorPos=true;
        }
        trailAlpha = hasHint() ? 0.95 : Math.max(hard()?0.42:0.55,(hard()?0.76:1)-since/total*0.45);
        nodeAlpha = hasHint() ? 0.95 : 0;
      } else { state='input'; tStart=now; tAnswer=now; sfxBuzzStop(); sfxTurn(); syncUI(); }
    }
    if(state==='input'||state==='bite'||state==='misswait'||state==='clear'||state==='retry'){
      const ageS=Math.max(0,(now-tStart)/1000);
      const limit=coilTotal();
      if(state==='input' && !tut && limit>0 && (now-tAnswer)/1000>limit){
        combo=0; bumps++; sfxBite(); triggerBite(); syncUI();
      }
      trailFrom = cursor+1;
      if(hard()){
        const period = night()?1100:1500;
        const breath = (Math.sin(now/period*Math.PI*2)+1)/2;
        const lo=night()?0.06:0.14, hi=night()?0.72:0.84;
        trailAlpha = lo + breath*(hi-lo);
        trailFade = true;
      } else {
        trailAlpha = Math.max(0.46, 0.88 - ageS*0.03);
      }
      if(state==='input' && hasHint()){
        const hold = tut ? 2.6 : (800-(level-1)*150)/1000;
        nodeAlpha = ageS<hold ? 0.92 : Math.max(0, 0.92*(1-(ageS-hold)/0.5));
      } else nodeAlpha=0;
      actorIdx = n;
      actorAlpha = (state==='input') ? 0.95 : 0;
    }

    const upto = state==='show' ? trailUpto : n;
    if(trailAlpha>0.02) drawTrail(path, upto, trailAlpha, trailFrom, trailFade, ghostSeg);
    for(let i=0;i<cursor && i<n;i++){
      ctx.fillStyle='rgba(197,68,47,.85)';
      ctx.beginPath(); ctx.arc(path[i+1].x,path[i+1].y,3,0,Math.PI*2); ctx.fill();
    }
    if(nodeAlpha>0.02){
      for(let i=cursor;i<n;i++) drawNode(path[i+1].x,path[i+1].y,dirs[i],nodeAlpha);
    }
    if(actorAlpha>0.02 && actorIdx>=1){
      if(!hasActorPos){
        const p=path[Math.min(actorIdx,n)];
        ax=p.x; ay=p.y; atilt=(dirs[Math.max(0,Math.min(n-1,actorIdx-1))]||1)*0.2;
      }
      lastActor={x:ax,y:ay,feint:hasActorPos};
      drawFly(ax, ay, -1, actorAlpha, 72, atilt);
    }
    for(const bt of bites){
      const age=(now-bt.t)/1000;
      if(age<0.38){
        const k=age/0.38, e=k*k*(3-2*k);
        drawFly(bt.x0+(bt.tx-bt.x0)*e, bt.y0+(bt.ty-bt.y0)*e, -1, 1, 68, 0.3);
      } else if(age<0.78){
        const k=(age-0.38)/0.4;
        drawFront(bt.tx, bt.ty-14, 1-Math.min(1,k*1.6), 48, 1);
      }
    }
    for(const bt of bites) if(bt.landed) drawBump(bt.tx, bt.ty-2, now);
    for(const b of bursts) drawBurst(b,now);
    drawHUD(now);
  }

  function frame(now){
    ctx.clearRect(0,0,W,H);
    if(state==='idle') drawCover(now);
    else if(state==='board') drawBoard(now);
    else if(state==='over') drawOver(now);
    else drawScene(now);
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);

  function press(act){
    const el=document.getElementById(act==='up'?'kUp':act==='down'?'kDown':'kOk');
    if(el){ el.classList.add('down'); setTimeout(()=>el.classList.remove('down'),110); }
    if(act==='ok') ok(); else input(act==='up'?-1:1);
  }
  cv.addEventListener('pointerdown',()=>{
    if(state==='idle'||state==='over'||state==='board') ok();
  });
  document.querySelectorAll('.key').forEach(el=>{
    el.addEventListener('pointerdown',e=>{ e.preventDefault(); press(el.dataset.act); });
  });
  window.addEventListener('keydown',e=>{
    if(e.repeat) return;
    const k=e.key.toLowerCase();
    if(k==='arrowup'||k==='w'){ e.preventDefault(); press('up'); }
    else if(k==='arrowdown'||k==='s'){ e.preventDefault(); press('down'); }
    else if(k===' '||k==='enter'){ e.preventDefault(); press('ok'); }
    else if(k==='b'){ e.preventDefault(); toggleBoard(); }
  });
  document.getElementById('btnReset').addEventListener('click',start);
  document.getElementById('btnTutorial').addEventListener('click',startTutorial);
  document.getElementById('btnBoard').addEventListener('click',toggleBoard);
  document.getElementById('btnShuffle').addEventListener('click',()=>{ mosqIdx=(mosqIdx+1)%MOSQ_IMG.length; syncUI(); });
  document.getElementById('btnClear').addEventListener('click',()=>{
    ['best','bestLv','kills','types','tut'].forEach(k=>localStorage.removeItem('inkmos4_'+k));
    restart(); syncUI();
  });
  document.getElementById('btnMute').addEventListener('click',e=>{
    mute=!mute; e.target.textContent = mute ? '音效：关' : '音效：开';
    if(mute) sfxBuzzStop(); else if(state==='show') sfxBuzzStart();
  });
  document.getElementById('btnTrySlap').addEventListener('click',()=>{ const m=mute; mute=false; sfxHit(); mute=m; });
  document.getElementById('btnTryBuzz').addEventListener('click',()=>{
    const m=mute; mute=false; sfxBuzzStart(); setTimeout(()=>{sfxBuzzStop(); mute=m;},1100);
  });
  document.getElementById('btnTryBite').addEventListener('click',()=>{ const m=mute; mute=false; sfxBite(); mute=m; });
  document.getElementById('btnJump10').addEventListener('click',()=>jump(10));
  document.getElementById('btnJump15').addEventListener('click',()=>jump(15));

  window.__dbg=()=>({
    state, level, cursor, dirs, rounds:roundsNow(), bumps, combo, over, tut, bonus, coilTotal:coilTotal(), answerSec:answerSec(),
    mosqIdx, mtype, typeName:TYPES[mtype].name, typeKey:TYPES[mtype].key, fastStep, ghostStep, feintStep,
    durs:lastDurs, actor:lastActor, buzz:!!buzzNode, mute, coil:coilProgress(performance.now()),
    bursts:bursts.length, burstPos:bursts[0]?[bursts[0].x,bursts[0].y]:null,
    endPos:path[roundsNow()]?[path[roundsNow()].x,path[roundsNow()].y]:null,
    best:store.best, bestLv:store.bestLv, kills:store.kills, types:store.types, tutDone:store.tut,
    rank:rankOf(store.bestLv).name
  });
  window.__press=press;
  window.__force=(type,lv)=>{ mosqIdx=type; jump(lv); };
  window.__cover=restart;
  window.__store=store;
  syncUI();
})();
