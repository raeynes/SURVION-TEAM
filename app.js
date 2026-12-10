/* ================= KONFIGURASI ================= */
let BROKER_HOST = "broker.hivemq.com", BROKER_PORT = "8884";
try{
  BROKER_HOST = localStorage.getItem("brokerHost") || BROKER_HOST;
  BROKER_PORT = localStorage.getItem("brokerPort") || BROKER_PORT;
}catch(e){}
const brokerUrl = () => /^wss?:\/\//i.test(BROKER_HOST) ? BROKER_HOST : "wss://" + BROKER_HOST + ":" + BROKER_PORT + "/mqtt";
const BATAS_PANAS = 45.0;          // sama dengan BATAS_SUHU_C di firmware
const PWM_MIN = 100, PWM_MAX = 255; // sama dengan constrain() di firmware
const STEP_SERVO = 5, INTERVAL_SERVO = 70;
const CAPIT_BUKA_ARAH = +1;        // ubah ke -1 jika BUKA/TUTUP terbalik
const LENGAN_NAIK_ARAH = -1;       // ubah ke +1 jika NAIK/TURUN terbalik
const OFFLINE_MS = 6000;           // ESP32 mengirim telemetri tiap 2 dtk (TELEMETRI_MS); 6 dtk = 3x terlewat
const FIREBASE_KADALUARSA_MS = 5000; // status Firebase kembali "Menunggu" jika tak ada laporan baru selama ini

let NAMA = "mobil_survion";
try{ NAMA = localStorage.getItem("namaMobil") || NAMA; }catch(e){}
const T = s => NAMA + "/" + s;
const $ = id => document.getElementById(id);
const clamp = (v,a,b) => Math.min(b, Math.max(a, v));

/* ================= LOG ================= */
function log(msg){
  const d = document.createElement("div");
  const n = new Date(), p = x => String(x).padStart(2,"0");
  d.innerHTML = '<span class="t">[' + p(n.getHours()) + ":" + p(n.getMinutes()) + ":" + p(n.getSeconds()) + "]</span> » ";
  d.appendChild(document.createTextNode(msg));
  const term = $("term"); term.appendChild(d);
  while(term.children.length > 200) term.removeChild(term.firstChild);
  term.scrollTop = term.scrollHeight;
}
$("btnClr").onclick = () => { $("term").innerHTML = ""; };

/* ================= STATUS PILL ================= */
function pill(id, cls, txt){ const e = $(id); e.className = "pill " + cls; e.querySelector("span").textContent = txt; }

/* ================= MQTT ================= */
let client = null, connected = false, lastSeen = 0, espOnline = false;
let fbLast = "", fbSeen = 0;        // status Firebase terakhir & waktu diterimanya
function connect(){
  if(client){ try{ client.end(true); }catch(e){} }
  connected = false; pill("pBroker","bad","Broker Terputus");
  if(typeof mqtt === "undefined"){ log("Library MQTT gagal dimuat (cek file mqtt.min.js)."); return; }
  client = mqtt.connect(brokerUrl(), {
    clientId: "dash_" + NAMA + "_" + Math.random().toString(16).slice(2,8),
    reconnectPeriod: 2000, connectTimeout: 8000, clean: true
  });
  client.on("connect", () => {
    connected = true; pill("pBroker","ok","Broker Terhubung");
    log("MQTT terhubung (" + BROKER_HOST + ") — topik: " + NAMA + "/…");
    ["suhu","ambient","waktu","sd","firebase","serial","lengan","capit"].forEach(s => client.subscribe(T(s)));
    pub(T("kecepatan"), $("sPwm").value);
  });
  client.on("reconnect", () => { connected = false; pill("pBroker","wait","Menyambung ulang…"); });
  client.on("close",     () => { connected = false; pill("pBroker","bad","Broker Terputus"); });
  client.on("error",     e  => log("MQTT error: " + e.message));
  client.on("message", onMsg);
}
function pub(topic, msg){ if(client && connected) client.publish(topic, String(msg)); }

/* ================= PESAN MASUK ================= */
function onMsg(topic, buf){
  const m = buf.toString().trim();
  const k = topic.slice(NAMA.length + 1);
  if(["suhu","waktu","sd","firebase","serial"].includes(k)) lastSeen = Date.now();

  if(k === "suhu"){ const v = parseFloat(m); if(!isNaN(v)) addTemp(v); }
  else if(k === "ambient"){ const v = parseFloat(m); if(!isNaN(v)) addAmbient(v); }
  else if(k === "waktu"){ rtcStr = m; $("vRtc").textContent = m; $("subRtc").textContent = "Sinkron dari DS3231"; }
  else if(k === "sd"){ $("vSd").textContent = m; $("subSd").textContent = "Log CSV tiap 3 detik"; }
  else if(k === "firebase"){
    // Firmware melapor tiap ~1 dtk selama suhu >= batas: pill diperbarui terus, log hanya saat status berubah
    fbSeen = Date.now();
    const ok = m.startsWith("Terkirim");
    pill("pFb", ok ? "ok" : "bad", "Firebase " + (ok ? "Terkirim" : "Gagal"));
    if(m !== fbLast){ log("Firebase: " + m); fbLast = m; }
  }
  else if(k === "serial") log(m);
  else if(k === "lengan"){ if(Date.now() - pubAt.lengan > 600 && !holdingServo) setArm(parseInt(m), false); }
  else if(k === "capit"){  if(Date.now() - pubAt.capit  > 600 && !holdingServo) setGrip(parseInt(m), false); }
}
setInterval(() => {
  const on = lastSeen && (Date.now() - lastSeen) < OFFLINE_MS;
  if(on !== espOnline){
    espOnline = on;
    log("Status ESP32: " + (on ? "online" : "offline"));
    if(!on){ $("subRtc").textContent = "ESP32 offline"; $("subSd").textContent = "Menunggu data"; }
  }
  pill("pEsp", on ? "ok" : "bad", on ? "ESP32 Online" : "ESP32 Offline");

  // Tidak ada laporan Firebase baru (suhu sudah di bawah batas) -> kembali ke "Menunggu"
  if(fbSeen && Date.now() - fbSeen > FIREBASE_KADALUARSA_MS){
    pill("pFb", "wait", "Firebase Menunggu"); fbSeen = 0; fbLast = "";
  }
}, 1000);

/* ================= TOMBOL TAHAN: GERAK ================= */
let arahAktif = null, rep = null, arahTerakhir = "STOP";
function kirimArah(a){ pub(T("arah"), a); arahTerakhir = a; }
function mulai(btn){
  const d = btn.dataset.dir; if(arahAktif === d) return;
  arahAktif = d; btn.classList.add("active"); kirimArah(d);
  clearInterval(rep); rep = setInterval(() => kirimArah(d), 150);
  if(navigator.vibrate) navigator.vibrate(15);
}
function berhenti(){
  clearInterval(rep); rep = null;
  document.querySelectorAll(".hold.active[data-dir]").forEach(b => b.classList.remove("active"));
  if(arahAktif !== null || arahTerakhir !== "STOP"){ kirimArah("STOP"); setTimeout(() => kirimArah("STOP"), 80); }
  arahAktif = null;
}
document.querySelectorAll(".hold[data-dir]").forEach(btn => {
  btn.addEventListener("pointerdown", e => { e.preventDefault(); btn.setPointerCapture(e.pointerId); mulai(btn); });
  ["pointerup","pointercancel","lostpointercapture"].forEach(ev => btn.addEventListener(ev, berhenti));
});
document.addEventListener("contextmenu", e => { if(e.target.closest(".hold,.btnbox")) e.preventDefault(); });
window.addEventListener("blur", () => { berhenti(); stopServo(); });
document.addEventListener("visibilitychange", () => { if(document.hidden){ berhenti(); stopServo(); } });

const KEYMAP = {ArrowUp:"MAJU",w:"MAJU",ArrowDown:"MUNDUR",s:"MUNDUR",ArrowLeft:"KIRI",a:"KIRI",ArrowRight:"KANAN",d:"KANAN"};
window.addEventListener("keydown", e => {
  if(e.repeat) return; const d = KEYMAP[e.key];
  if(d){ e.preventDefault(); mulai(document.querySelector('.hold[data-dir="' + d + '"]')); }
  if(e.key === " "){ e.preventDefault(); emergency(); }
});
window.addEventListener("keyup", e => { if(KEYMAP[e.key]) berhenti(); });

/* ================= EMERGENCY STOP ================= */
function emergency(){
  berhenti(); stopServo();
  for(let i = 0; i < 3; i++) setTimeout(() => kirimArah("STOP"), i * 100);
  log("EMERGENCY STOP dikirim");
  if(navigator.vibrate) navigator.vibrate([60,40,60]);
}
$("btnEmerg").addEventListener("pointerdown", e => { e.preventDefault(); emergency(); });

/* ================= PWM ================= */
function setPwm(v, kirim){
  v = clamp(Math.round(v / 5) * 5, PWM_MIN, PWM_MAX);
  $("sPwm").value = v;
  $("sPwm").style.setProperty("--p", ((v - PWM_MIN) / (PWM_MAX - PWM_MIN) * 100) + "%");
  $("pwmTxt").textContent = "⚡ PWM " + v + " (" + Math.round(v / 255 * 100) + "%)";
  if(kirim) pub(T("kecepatan"), v);
}
let pwmLast = 0, pwmPend = null;
$("sPwm").addEventListener("input", e => {
  const v = +e.target.value; setPwm(v, false);
  if(Date.now() - pwmLast > 100){ pub(T("kecepatan"), $("sPwm").value); pwmLast = Date.now(); }
  else { clearTimeout(pwmPend); pwmPend = setTimeout(() => { pub(T("kecepatan"), $("sPwm").value); pwmLast = Date.now(); }, 100); }
});
$("sPwm").addEventListener("change", () => pub(T("kecepatan"), $("sPwm").value));
$("pwmMin").onclick  = () => setPwm(+$("sPwm").value - 10, true);
$("pwmPlus").onclick = () => setPwm(+$("sPwm").value + 10, true);
setPwm(150, false);

/* ================= SERVO: LENGAN & CAPIT ================= */
let arm = 90, grip = 90, holdingServo = false, servoTimer = null;
const pubAt = {lengan: 0, capit: 0};
function setArm(v, kirim){
  if(isNaN(v)) return; arm = clamp(v, 0, 180); $("tLengan").textContent = "Lengan (" + arm + "°)";
  if(kirim){ pub(T("lengan"), arm); pubAt.lengan = Date.now(); }
}
function setGrip(v, kirim){
  if(isNaN(v)) return; grip = clamp(v, 0, 180); $("tCapit").textContent = "Capit (" + grip + "°)";
  if(kirim){ pub(T("capit"), grip); pubAt.capit = Date.now(); }
}
function stopServo(){
  clearInterval(servoTimer); servoTimer = null; holdingServo = false;
  document.querySelectorAll(".hold.active:not([data-dir])").forEach(b => b.classList.remove("active"));
}
function bindServo(id, fn){
  const el = $(id);
  el.addEventListener("pointerdown", e => {
    e.preventDefault(); el.setPointerCapture(e.pointerId);
    holdingServo = true; el.classList.add("active"); fn();
    clearInterval(servoTimer); servoTimer = setInterval(fn, INTERVAL_SERVO);
  });
  ["pointerup","pointercancel","lostpointercapture"].forEach(ev => el.addEventListener(ev, stopServo));
}
bindServo("capBuka",  () => setGrip(grip + STEP_SERVO * CAPIT_BUKA_ARAH, true));
bindServo("capTutup", () => setGrip(grip - STEP_SERVO * CAPIT_BUKA_ARAH, true));
bindServo("lenNaik",  () => setArm(arm + STEP_SERVO * LENGAN_NAIK_ARAH, true));
bindServo("lenTurun", () => setArm(arm - STEP_SERVO * LENGAN_NAIK_ARAH, true));

/* ================= DATA SUHU & GRAFIK ================= */
const recs = [];          // {t, v, rtc}
const amb = [];           // {t, v}
let rtcStr = "";
function addTemp(v){
  recs.push({t: Date.now(), v, rtc: rtcStr});
  if(recs.length > 5000) recs.shift();
  const e = $("vTemp"); e.innerHTML = v.toFixed(1) + " <small>°C</small>"; e.classList.toggle("hot", v >= BATAS_PANAS);
  $("nData").textContent = recs.length; $("cnt").textContent = recs.length + " data";
  draw();
}
function addAmbient(v){
  amb.push({t: Date.now(), v}); if(amb.length > 5000) amb.shift();
  $("subTemp").textContent = "Ambient " + v.toFixed(1) + " °C"; draw();
}

const cv = $("chart"), ctx = cv.getContext("2d");
const TAMPIL = 180;       // titik terakhir yang digambar
function draw(){
  const dpr = window.devicePixelRatio || 1, w = cv.clientWidth, h = cv.clientHeight;
  if(!w || !h) return;
  if(cv.width !== Math.round(w*dpr) || cv.height !== Math.round(h*dpr)){ cv.width = Math.round(w*dpr); cv.height = Math.round(h*dpr); }
  ctx.setTransform(dpr,0,0,dpr,0,0); ctx.clearRect(0,0,w,h);

  const a = recs.slice(-TAMPIL), b = amb.slice(-TAMPIL);
  const padL = 44, padR = 8, padT = 8, padB = 18, pw = w - padL - padR, ph = h - padT - padB;

  // Sumbu Y tetap 0–70°C (otomatis melebar jika ada data di luar rentang itu)
  let lo = 0, hi = 70, step = 10;
  const all = a.map(d => d.v).concat(b.map(d => d.v));
  if(all.length){
    const mn = Math.min(...all), mx = Math.max(...all);
    if(mn < 0)  lo = Math.floor(mn / 10) * 10;
    if(mx > 70) hi = Math.ceil(mx / 10) * 10;
    if(hi - lo > 100) step = 20;
  }
  const yOf = v => padT + ph * (1 - (v - lo) / (hi - lo));

  ctx.font = "10px system-ui"; ctx.textBaseline = "middle"; ctx.textAlign = "right";
  for(let g = lo; g <= hi + 1e-9; g += step){
    const y = yOf(g);
    ctx.strokeStyle = "#dbe8f8"; ctx.lineWidth = 1; ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(w - padR, y); ctx.stroke();
    ctx.fillStyle = "#6b84a8"; ctx.fillText((Math.abs(g) < 1e-9 ? 0 : +g.toFixed(2)).toString(), padL - 6, y);
  }
  ctx.save(); ctx.translate(11, padT + ph/2); ctx.rotate(-Math.PI/2); ctx.textAlign = "center"; ctx.fillStyle = "#6b84a8";
  ctx.fillText("Suhu (°C)", 0, 0); ctx.restore();

  if(BATAS_PANAS > lo && BATAS_PANAS < hi){
    const y = yOf(BATAS_PANAS);
    ctx.setLineDash([5,4]); ctx.strokeStyle = "#e11d48"; ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(w - padR, y); ctx.stroke(); ctx.setLineDash([]);
    ctx.fillStyle = "#e11d48"; ctx.textAlign = "left"; ctx.fillText("batas " + BATAS_PANAS + "°", padL + 4, y - 7);
  }

  if(!all.length) return;
  const ts = a.concat(b).map(d => d.t), t0 = Math.min(...ts), t1 = Math.max(...ts), span = Math.max(t1 - t0, 1);
  const xOf = t => padL + pw * ((t - t0) / span);

  function line(arr, col, fill){
    if(!arr.length) return;
    if(arr.length === 1){ ctx.beginPath(); ctx.arc(xOf(arr[0].t), yOf(arr[0].v), 4, 0, 7); ctx.fillStyle = col; ctx.fill(); return; }
    if(fill){
      const g = ctx.createLinearGradient(0, padT, 0, padT + ph); g.addColorStop(0, "rgba(30,136,229,.28)"); g.addColorStop(1, "rgba(30,136,229,0)");
      ctx.beginPath(); arr.forEach((d,i) => i ? ctx.lineTo(xOf(d.t), yOf(d.v)) : ctx.moveTo(xOf(d.t), yOf(d.v)));
      ctx.lineTo(xOf(arr[arr.length-1].t), padT + ph); ctx.lineTo(xOf(arr[0].t), padT + ph); ctx.closePath(); ctx.fillStyle = g; ctx.fill();
    }
    ctx.beginPath(); arr.forEach((d,i) => i ? ctx.lineTo(xOf(d.t), yOf(d.v)) : ctx.moveTo(xOf(d.t), yOf(d.v)));
    ctx.strokeStyle = col; ctx.lineWidth = 2; ctx.lineJoin = "round"; ctx.stroke();
    const l = arr[arr.length-1]; ctx.beginPath(); ctx.arc(xOf(l.t), yOf(l.v), 3.5, 0, 7); ctx.fillStyle = col; ctx.fill();
  }
  line(b, "#10b981", false);
  line(a, a.length && a[a.length-1].v >= BATAS_PANAS ? "#e11d48" : "#1e88e5", true);

  const hm = t => new Date(t).toLocaleTimeString("id-ID", {hour12:false});
  ctx.fillStyle = "#6b84a8"; ctx.textBaseline = "alphabetic"; ctx.textAlign = "left"; ctx.fillText(hm(t0), padL, h - 4);
  ctx.textAlign = "right"; ctx.fillText(hm(t1), w - padR, h - 4);
}
new ResizeObserver(draw).observe(cv.parentElement);
window.addEventListener("orientationchange", () => setTimeout(draw, 250));

/* ================= UNDUH DATA (CSV) ================= */
$("btnUnduh").addEventListener("click", () => {
  if(!recs.length){ log("Belum ada data suhu untuk diunduh."); return; }
  const csv = "waktu_perangkat,waktu_rtc,suhu_objek_c\n" +
    recs.map(r => new Date(r.t).toISOString() + "," + (r.rtc || "") + "," + r.v.toFixed(2)).join("\n");
  const url = URL.createObjectURL(new Blob([csv], {type:"text/csv"}));
  const a = document.createElement("a"), n = new Date(), p = x => String(x).padStart(2,"0");
  a.href = url; a.download = "suhu_team13_" + n.getFullYear() + p(n.getMonth()+1) + p(n.getDate()) + "_" + p(n.getHours()) + p(n.getMinutes()) + p(n.getSeconds()) + ".csv";
  document.body.appendChild(a); a.click(); a.remove(); setTimeout(() => URL.revokeObjectURL(url), 2000);
  log("Data diunduh (" + recs.length + " baris)");
});

/* ================= GANTI BROKER & NAMA MOBIL ================= */
const modal = $("modal");
$("btnGanti").addEventListener("click", () => {
  $("inBroker").value = BROKER_HOST; $("inPort").value = BROKER_PORT; $("inMobil").value = NAMA;
  modal.hidden = false;
});
$("mBatal").onclick = () => { modal.hidden = true; };
modal.addEventListener("pointerdown", e => { if(e.target === modal) modal.hidden = true; });
$("mReset").onclick = () => { $("inBroker").value = "broker.hivemq.com"; $("inPort").value = "8884"; $("inMobil").value = "mobil_survion"; };
$("mSimpan").onclick = () => {
  const b = $("inBroker").value.trim().replace(/^mqtts?:\/\//i, "").replace(/\/+$/, "");
  const p = ($("inPort").value.trim() || "8884").replace(/\D/g, "") || "8884";
  const m = $("inMobil").value.trim().replace(/[\s\/#+]/g, "");
  if(!b || !m){ alert("Nama broker dan nama mobil tidak boleh kosong."); return; }
  BROKER_HOST = b; BROKER_PORT = p; NAMA = m;
  try{ localStorage.setItem("brokerHost", b); localStorage.setItem("brokerPort", p); localStorage.setItem("namaMobil", m); }catch(e){}
  lastSeen = 0; fbSeen = 0; fbLast = ""; pill("pFb", "wait", "Firebase Menunggu");
  modal.hidden = true;
  log("Pengaturan disimpan — broker: " + b + ", mobil: " + m);
  connect();
};

/* ================= LAYAR PENUH + LANDSCAPE ================= */
let wl = null;
async function keepAwake(){ try{ if("wakeLock" in navigator) wl = await navigator.wakeLock.request("screen"); }catch(e){} }
document.addEventListener("visibilitychange", () => { if(!document.hidden && document.fullscreenElement) keepAwake(); });
$("btnFull").addEventListener("click", async () => {
  try{
    if(!document.fullscreenElement){
      await document.documentElement.requestFullscreen({navigationUI:"hide"});
      try{ await screen.orientation.lock("landscape"); }catch(e){}
      keepAwake();
    }else{
      try{ screen.orientation.unlock(); }catch(e){}
      await document.exitFullscreen();
    }
  }catch(e){ log("Layar penuh tidak didukung browser ini."); }
});
document.addEventListener("fullscreenchange", () => {
  $("btnFull").textContent = document.fullscreenElement ? "✕ Keluar" : "⛶ Layar Penuh";
  setTimeout(draw, 200);
});

/* ================= START ================= */
log("Dashboard siap. Menunggu koneksi broker…");
connect(); draw();