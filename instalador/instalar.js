// Graba el firmware con esptool-js y luego configura la placa por el mismo cable (ver cableLine en main/net.cpp).
import {ESPLoader,Transport,WebUSBSerialPort} from "./esptool.js";
import {serialApi,setOtherPort,usbSerialNeeded} from "./usbserial.js";
const $=i=>document.getElementById(i),wait=t=>new Promise(r=>setTimeout(r,t)),ESP=0x303a,serial=serialApi();
// Chips USB-serie del conector "UART"/"COM" de muchas placas: CH340/CH343, CP210x, FTDI y PL2303. En Android no hay Web Serial por USB: va por WebUSB, que aqui no sabe hablar con CP210x ni PL2303.
const BRIDGES=usbSerialNeeded()?[0x1a86,0x0403]:[0x1a86,0x10c4,0x0403,0x067b],isEsp=p=>p.getInfo().usbVendorId===ESP;setOtherPort(d=>new WebUSBSerialPort(d));
const log=t=>{const l=$("lo");l.textContent=(l.textContent+t+"\n").slice(-8000);l.scrollTop=l.scrollHeight};
const say=(t,x="",p)=>{$("st").textContent=t;$("tx").textContent=x;$("pg").hidden=p===undefined;if(p===null)$("pg").removeAttribute("value");else if(p!==undefined)$("pg").value=p};
const mode=()=>document.querySelector("[name=m]:checked").value,boxes=["a","b","t"];let flashed=false,busy=false;
function opts(){$("d").disabled=$("d").hidden=mode()==="upd";const dmr=!!$("id").value;$("nw").hidden=!dmr;$("nw").disabled=!dmr;let any=false;for(const b of boxes){const d=document.querySelector(`[data-o=${b}]`),on=$(b).checked;any||=on;d.hidden=!on;d.querySelectorAll("input").forEach(i=>{i.disabled=!on;i.required=on})}$("sx").hidden=!any;$("sf").disabled=!any;$("go").textContent=flashed?"Enviar los datos a la placa":mode()==="upd"?"Conectar la placa y actualizar":"Conectar la placa e instalar"}
document.querySelectorAll("[data-l]").forEach(b=>{b.setAttribute("aria-pressed",b.dataset.l===LANG);b.onclick=()=>{localStorage.lang=b.dataset.l;location.reload()}});
$("sf").value=50+Math.floor(Math.random()*49);$("f").oninput=opts;opts();
if(!serial){$("nob").hidden=false;$("go").disabled=true}
fetch("version.txt").then(r=>r.ok?r.text():"").then(t=>$("ver").textContent=t.trim()||"de prueba").catch(()=>{});
function data(){const call=$("call").value.toUpperCase(),full=+($("id").value+$("sf").value),L=[];if($("id").value){if($("a").checked)L.push(["ADN Systems",$("as").value,$("ap").value]);if($("b").checked)L.push(["BrandMeister",$("bs").value,$("bp").value]);if($("t").checked)L.push(["TGIF","tgif.network",$("tp").value])}
return{lang:LANG,key:$("k").value,call,ssid:$("s").value,pass:$("p").value,nets:L.map(([name,host,pass])=>({kind:3,name,host:host.trim(),port:62031,call,id:full,pass}))}}
async function pick(){const l=(await serial.getPorts()).filter(isEsp);return l.length===1?l[0]:serial.requestPort({filters:[ESP,...BRIDGES].map(usbVendorId=>({usbVendorId}))})}
// La PSRAM que lleva dentro el chip decide el fichero: 2 MB (quad) u 8 MB (octal). Las que no llevan no sirven.
async function image(es,chip){
	if(!/ESP32-S3/.test(chip))throw Error("Esta placa es "+chip+". Hace falta una ESP32-S3 con PSRAM");const c=await es.chip.getPsramCap(es);log("PSRAM: "+c);
	if(c!==1&&c!==2)throw Error("Esta ESP32-S3 no lleva la PSRAM que hace falta (2 u 8 MB)");return c===1?"mmdvmhost-esp32-r8-completo.bin":"mmdvmhost-esp32-completo.bin"}
async function firmware(name){const r=await fetch(name,{cache:"no-cache"});if(!r.ok)throw Error("No se pudo descargar el firmware");const fw=new Uint8Array(await r.arrayBuffer());if(fw[0]!==0xE9||fw.length<1e6)throw Error("El firmware descargado no es válido");return fw}
async function flash(port,erase){
	const tr=new Transport(port,false);try{const es=new ESPLoader({transport:tr,baudrate:460800,terminal:{clean(){},writeLine:log,write:log}});say("Conectando con la placa…","",null);const chip=await es.main();const fw=await firmware(await image(es,chip));
	// Al actualizar se salta 0x9000-0xDFFF, donde estan los ajustes.
	const parts=erase?[[0,fw.length]]:[[0,0x9000],[0xE000,fw.length]],tot=parts.reduce((a,[x,y])=>a+y-x,0),done=parts.map(()=>0);say(erase?"Borrando la placa…":"Preparando…","Puede tardar un poco. No desconectes el cable.",null);
	await es.writeFlash({fileArray:parts.map(([x,y])=>({data:fw.slice(x,y),address:x})),flashMode:"keep",flashFreq:"keep",flashSize:"keep",eraseAll:erase,compress:true,reportProgress:(i,w,t)=>{done[i]=w/t*(parts[i][1]-parts[i][0]);const q=Math.round(done.reduce((a,b)=>a+b)/tot*100);say("Grabando… "+q+" %","No desconectes el cable.",q)}});
	await es.after("hard_reset")}finally{await tr.disconnect().catch(()=>{})}}
// Dialogo con la placa: manda lineas y espera las respuestas "@@{...}". Al reiniciarse el puerto puede desaparecer y volver.
class Cable{constructor(p){this.p=p;this.q=[];this.run=true;this.up=false;this.loop()}
async loop(){while(this.run){try{const g=(await serial.getPorts()).filter(isEsp);if(g.length&&!g.includes(this.p))this.p=g[0];await this.p.open({baudRate:115200});this.up=true;this.rd=this.p.readable.getReader();const d=new TextDecoder();let b="";for(;;){const{value,done}=await this.rd.read();if(done)break;b+=d.decode(value,{stream:true});const l=b.split(/\r?\n/);b=l.pop().slice(-4096);for(const x of l){if(x.startsWith("@@")){try{this.q.push(JSON.parse(x.slice(2)))}catch(e){}}else if(x&&!/clave/.test(x))log(x)}}}catch(e){log("cable: "+e.message)}
this.up=false;try{this.rd?.releaseLock()}catch(e){}this.rd=null;try{await this.p.close()}catch(e){}if(this.run)await wait(700)}}
async send(t){if(!this.up)return;const w=this.p.writable.getWriter();try{const d=new TextEncoder().encode("\n"+t+"\n");for(let i=0;i<d.length;i+=64)await Promise.race([w.write(d.slice(i,i+64)),wait(2000).then(()=>{throw Error("la placa no lee")})])}finally{w.releaseLock()}}
async ask(t,ok,ms,every=1500){const end=Date.now()+ms;let next=0;while(Date.now()<end){if(this.up&&Date.now()>next){next=Date.now()+every;try{await this.send(t)}catch(e){log("cable: "+e.message)}}await wait(100);while(this.q.length){const a=this.q.shift();if(ok(a))return a}}return null}
async end(){this.run=false;try{await this.rd?.cancel()}catch(e){}}}
function done(ip){$("st").textContent="¡Listo!";$("pg").hidden=true;const a=document.createElement("a");a.href=a.textContent="http://"+ip+"/";a.target="_blank";a.rel="noopener";$("tx").replaceChildren("Abre esta dirección en el móvil, conectado a la misma WiFi: ",a,document.createElement("br"),"Entra con el usuario admin y tu clave. Ya puedes enchufar la placa donde quieras.")}
$("f").onsubmit=async e=>{e.preventDefault();if(busy)return;busy=true;const upd=mode()==="upd",cfg=upd?null:data();let cb=null,half=false;$("go").disabled=true;$("re").hidden=true;$("lo").textContent="";$("w").hidden=false;$("w").classList.remove("bad");
try{say("Elige la placa en la ventana del navegador","Suele llamarse USB JTAG/serial debug unit, o USB Serial si usas el conector UART.");const port=await pick();$("f").hidden=true;$("w").scrollIntoView();if(!flashed)await flash(port,!upd);if(!upd)flashed=true;
// El firmware solo lee los datos por el USB propio del chip: por el conector UART se graba, pero no se configura.
if(!isEsp(port)){if(upd)say("Actualizada","La placa conserva tus ajustes.");else say("Placa grabada, faltan tus datos","Este conector solo sirve para grabar. Pasa el cable al otro conector USB de la placa, pulsa «Volver a los datos» y envíalos. O conecta el móvil a la WiFi MMDVM-XXXX que crea la placa y rellénalos allí.");half=!upd;return}
say("Esperando a que arranque…","",null);cb=new Cable(port);const h=await cb.ask("MMDVM?",a=>a.mmdvm,45000);if(!h)throw Error("La placa está grabada, pero no contesta. Desconéctala, vuelve a conectarla y prueba otra vez");
if(cfg){say("Enviando tus datos…","",null);const r=await cb.ask("MMDVM!"+JSON.stringify(cfg),a=>a.ok||a.error,15000,6000);if(!r)throw Error("La placa no ha confirmado los datos");if(r.error)throw Error(r.error)}else if(!h.own){say("Actualizada","La placa no tiene ajustes guardados. Elige Estrenar para ponerle tus datos.");return}
say("Conectando a tu WiFi…","",null);const t0=Date.now(),w=await cb.ask("MMDVM?",a=>a.up||cfg&&a.reason&&Date.now()-t0>14000,45000);if(w&&w.up)return done(w.ip);throw Error(w&&w.reason===201?"No encuentra esa WiFi. Revisa el nombre y que sea de 2,4 GHz":cfg?"No se pudo conectar a la WiFi. Revisa el nombre y la clave":"Actualizada, pero no conecta con la WiFi guardada")}
catch(x){log(String(x.stack||x));$("w").classList.add("bad");say("No ha terminado",x.name==="NotFoundError"?"No has elegido ninguna placa":x.message)}
finally{if(cb)await cb.end();busy=false;$("go").disabled=false;opts();const bad=half||$("w").classList.contains("bad");$("w").dataset.half=half?1:"";$("re").hidden=!$("f").hidden;$("re").textContent=bad?"Volver a los datos":"Instalar otra placa"}};
$("re").onclick=()=>{if(!$("w").classList.contains("bad")&&!$("w").dataset.half)flashed=false;$("f").hidden=false;$("w").hidden=true;opts()};
