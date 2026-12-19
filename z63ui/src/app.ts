import { Camera, events, type Status } from "./mygo";
import { hold, release, releaseAll, onHeld } from "./keys";
import { attachTouch, onTouchError } from "./touch";
import { monitor } from "./screen";
import { $, toast } from "./util";

const canvas = $<HTMLCanvasElement>("canvas");
const controls = document.querySelectorAll<HTMLButtonElement>("button:not(#restart)");
const restart = $<HTMLButtonElement>("#restart");
const error = (e: unknown) => toast(String(e), "error");
let state = "", run = "", ready = false;
function select(mode: string) {
  for (const id of ["photo","video"])
    $("#"+id).setAttribute("aria-pressed", String(mode === id));
}
function update() {
  for (const b of controls) b.disabled = state !== "running" || !ready;
  restart.disabled = state === "starting";
  $("#note").textContent = state === "running" && ready ? "" :
    ["running","starting",""].includes(state) ? "正在启动…" : "模拟器已停止，请重启";
}
function status(s: Status) {
  if (run !== s.run) { run = s.run; ready = false; select("photo"); }
  state = s.state;
  update();
}
update();
events.status.on(status);
Camera.status().then(status).catch(error);
monitor(canvas, () => { if (!ready) { ready = true; update(); } });
attachTouch(canvas);
onTouchError(error);
restart.onclick = async () => {
  restart.disabled = true;
  try { await Camera.restart(); } catch(e) { error(e); } finally { update(); }
};
for (const id of ["photo","video"]) {
  $("#"+id).onclick = async () => {
    try { await Camera.setKeys(0, ["lever="+id]); select(id); } catch(e) { error(e); }
  };
}
const bindings: Record<string,string> = {
  ArrowUp:"up", ArrowDown:"down", ArrowLeft:"left", ArrowRight:"right",
  Enter:"ok", KeyM:"menu", KeyI:"i", KeyD:"disp", Space:"half",
};
const held = new Map<string,number>();
function down(k:string) {
  if (!ready || state !== "running" || held.has(k)) return;
  held.set(k,performance.now()); hold(k);
}
function up(k:string) {
  const t = held.get(k);
  if (t === undefined) return;
  setTimeout(() => {
    if (held.get(k) === t) { held.delete(k); release(k); }
  }, Math.max(0, 220 - (performance.now()-t)));
}
for (const button of document.querySelectorAll<HTMLButtonElement>("button[data-key]")) {
  const key = button.dataset.key!;
  button.onpointerdown = e => {
    if (e.button !== 0) return;
    e.preventDefault(); button.setPointerCapture(e.pointerId); down(key);
  };
  button.onlostpointercapture = button.onpointerup = button.onpointercancel = () => up(key);
  button.onclick = e => { if (!e.detail) { down(key); up(key); } };
  onHeld(keys => button.classList.toggle("held",keys.has(key)));
}
window.onkeydown = e => {
  const k = bindings[e.code];
  if (!k || e.metaKey || e.ctrlKey || e.altKey) return;
  e.preventDefault(); if (!e.repeat) down(k);
};
window.onkeyup = e => { const k = bindings[e.code]; if (k) up(k); };
window.onblur = () => { held.clear(); releaseAll(); };
