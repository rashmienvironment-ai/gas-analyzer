#include <WiFi.h>
#include <WebServer.h>
#include <ModbusRTU.h>
#include <Update.h>
#include <Preferences.h>
#define RXD2 16
#define TXD2 17
#define RS485_EN 4
#define LED_PIN 2
const char* apName="MAGIC";
const char* apPassword="12345678";
const char* otaUser="admin";
const char* otaPassword="admin";
ModbusRTU mb;
WebServer server(80);
Preferences preferences;
const char* names[]={"SO2","NO","PM"};
struct OldChannel { uint32_t enabled, reg, low, high; };
struct OldConfig { uint32_t version, slave, minutes, seconds; OldChannel ch[3]; };
struct Channel { uint32_t enabled, reg, low, high, minutes, seconds; };
struct Config { uint32_t version, slave; Channel ch[3]; };
Config cfg={2,3,{{0,40002,2,28,14,0},{0,40003,2,28,14,0},{1,40001,2,28,14,0}}};
uint16_t values[3]={0,0,0};
unsigned long previousMillis[3]={0,0,0},ledStartMillis=0,otaRestartMillis=0,configRestartMillis=0;
bool ledBlinking=false,otaSuccess=false,otaFailed=false,otaRestartPending=false,configRestartPending=false;
bool valid(const Config& c){
 if(c.version!=2 || c.slave<1 || c.slave>247) return false;
 for(int i=0;i<3;i++){
  const Channel& p=c.ch[i];
  if(p.minutes>59 || p.seconds>59 || p.minutes+p.seconds==0 || p.enabled>1 || p.reg<40001 || p.reg>40100 || p.low>p.high || p.high>65535) return false;
  for(int j=0;j<i;j++) if(p.enabled && c.ch[j].enabled && p.reg==c.ch[j].reg) return false;
 } return true;
}
void loadSavedSettings(){
 if(!preferences.begin("magic",true)) return;
 Config saved;
 if(preferences.getBytesLength("multi")==sizeof(saved) && preferences.getBytes("multi",&saved,sizeof(saved))==sizeof(saved) && valid(saved)) cfg=saved;
 else {
 Config legacy=cfg;
 OldConfig old;
 if(preferences.getBytesLength("multi")==sizeof(old) && preferences.getBytes("multi",&old,sizeof(old))==sizeof(old) && old.version==1){
 legacy.slave=old.slave;
 for(int i=0;i<3;i++) legacy.ch[i]={old.ch[i].enabled,old.ch[i].reg,old.ch[i].low,old.ch[i].high,old.minutes,old.seconds};
 }else{
 legacy.slave=preferences.getInt("slave",3);
 for(int i=0;i<3;i++){legacy.ch[i].minutes=preferences.getInt("minutes",14);legacy.ch[i].seconds=preferences.getInt("seconds",0);}
 legacy.ch[2].low=preferences.getInt("zero",2);legacy.ch[2].high=preferences.getInt("span",28);
 }
 if(valid(legacy)) cfg=legacy;
 }
 preferences.end();
}
bool saveConfig(const Config& c){
 if(!preferences.begin("magic",false)) return false;
 bool ok=preferences.putBytes("multi",&c,sizeof(c))==sizeof(c);
 preferences.end(); return ok;
}
void generateValue(int i){
 if(cfg.ch[i].enabled){
 values[i]=random((long)cfg.ch[i].low,(long)cfg.ch[i].high+1);
 mb.Hreg((uint16_t)(cfg.ch[i].reg-40001),values[i]);
 Serial.printf("SIMULATED %s: %u\n",names[i],values[i]);
 }
}
bool number(const String& key,uint32_t& out){
 if(!server.hasArg(key)) return false;
 String s=server.arg(key); if(!s.length() || s.length()>5) return false;
 out=0; for(unsigned i=0;i<s.length();i++){if(s[i]<'0'||s[i]>'9') return false;out=out*10+s[i]-'0';} return true;
}
const char page[] PROGMEM=R"HTML(<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1"><meta charset="utf-8"><title>MAGIC</title><style>
*{box-sizing:border-box}body{margin:0;background:#eaf4ff;color:#14345d;font:16px Arial}header{background:linear-gradient(120deg,#003c91,#008bd1);color:white;text-align:center;padding:25px;position:relative}h1{margin:0;letter-spacing:4px}header a{position:absolute;right:18px;top:18px;color:white;font-size:30px;text-decoration:none}main{max-width:800px;margin:auto;padding:16px}.card{background:white;border-radius:18px;padding:20px;margin-bottom:16px;box-shadow:0 5px 20px #15508018}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(125px,1fr));gap:12px}.tile{background:#edf6ff;padding:15px;border-radius:12px;text-align:center}.val{font-size:42px;color:#0756a8;font-weight:bold}label{display:block;margin:12px 0 5px}input[type=number]{width:100%;padding:12px;border:1px solid #b8cde0;border-radius:8px;font-size:18px}button{width:100%;padding:14px;background:#078b27;color:white;border:0;border-radius:10px;font-weight:bold;margin-top:16px}small{color:#527493}footer{text-align:center;padding:15px}a{color:#0756a8}.warn{color:#995500;font-weight:bold}</style></head><body><header><h1>MAGIC</h1><p>ESP32 MODBUS RTU CONTROLLER</p><a href="/set" title="Admin settings">&#9881;</a></header><main><div class="card"><div class="warn"></div><p id="status">Connecting...</p><div id="live" class="grid"></div><p id="info"></p></div><form class="card" id="form"><h2 id="heading">Update settings</h2><div id="fields"></div><button id="save">SAVE SETTINGS</button><p id="msg"></p></form><a href="/">Main dashboard</a></main><footer>2026–2027 &copy; SOURAV</footer><script>
const admin=location.pathname==='/set', $=id=>document.getElementById(id);let data;
function input(n,v,min,max){return `<input type="number" name="${n}" value="${v}" min="${min}" max="${max}" required>`}
async function get(){let r=await fetch('/settings',{cache:'no-store'});if(!r.ok)throw Error('Connection lost');return r.json()}
function render(d){$('status').textContent='DEVICE CONNECTED';$('live').innerHTML=d.ch.filter(p=>p.enabled).map(p=>`<div class="tile"><b>${p.name}</b><div class="val">${p.value}</div><small>Register ${p.reg}<br>${p.minutes} min ${p.seconds} sec</small></div>`).join('')||'All parameters OFF';$('info').textContent=`Slave ID: ${d.slave}`}
async function init(){try{data=await get();render(data);let h='';if(admin){$('heading').textContent='Administrator settings';$('save').textContent='SAVE & RESTART ESP32';h='<label>Slave ID (common)</label>'+input('slave',data.slave,1,247);data.ch.forEach((p,i)=>{h+=`<div class="card"><h3>${p.name}</h3><label><input type="checkbox" name="en${i}" ${p.enabled?'checked':''}> Enable parameter</label><label>Holding register</label>${input('reg'+i,p.reg,40001,40100)}</div>`});h+='<small>Save and restart to apply register mapping. Registers 40001–40100 are readable. Unassigned and disabled-only registers return 0 (simulation only).</small>'}else{$('heading').textContent='Value changing time & parameter ranges';h='';data.ch.forEach((p,i)=>{h+=`<h3>${p.name} (${p.enabled?'ON':'OFF'})</h3><div class="grid"><div><label>ZERO (Minimum)</label>${input('low'+i,p.low,0,65535)}</div><div><label>SPAN (Maximum)</label>${input('high'+i,p.high,0,65535)}</div><div><label>Minutes</label>${input('minutes'+i,p.minutes,0,59)}</div><div><label>Seconds</label>${input('seconds'+i,p.seconds,0,59)}</div></div>`})}$('fields').innerHTML=h;$('save').disabled=false}catch(e){$('msg').textContent=e.message}}
$('save').disabled=true;$('form').onsubmit=async e=>{e.preventDefault();$('save').disabled=true;let b=new URLSearchParams(new FormData(e.target));if(admin)for(let i=0;i<3;i++)b.set('en'+i,b.has('en'+i)?'1':'0');try{let r=await fetch(admin?'/set-modbus':'/set-values',{method:'POST',body:b});let t=await r.text();if(!r.ok)throw Error(t);$('msg').textContent=t;if(admin)return;}catch(e){$('msg').textContent=e.message}$('save').disabled=false};init();setInterval(async()=>{try{render(await get())}catch(e){$('status').textContent='CONNECTION LOST'}},1000);
</script></body></html>)HTML";
void handleSettings(){
 String s="{\"slave\":"+String(cfg.slave)+",\"ch\":[";
 for(int i=0;i<3;i++){if(i)s+=",";s+="{\"name\":\""+String(names[i])+"\",\"enabled\":"+String(cfg.ch[i].enabled)+",\"reg\":"+String(cfg.ch[i].reg)+",\"low\":"+String(cfg.ch[i].low)+",\"high\":"+String(cfg.ch[i].high)+",\"minutes\":"+String(cfg.ch[i].minutes)+",\"seconds\":"+String(cfg.ch[i].seconds)+",\"value\":"+String(values[i])+"}";}s+="]}";server.send(200,"application/json",s);
}
void saveRequest(bool admin){
 if(configRestartPending || otaRestartPending){server.send(409,"text/plain","Restart pending");return;}
 Config c=cfg;bool ok=true;
 if(admin){ok=number("slave",c.slave);for(int i=0;i<3;i++){ok=number("en"+String(i),c.ch[i].enabled)&&ok;ok=number("reg"+String(i),c.ch[i].reg)&&ok;}}
 else {for(int i=0;i<3;i++){ok=number("minutes"+String(i),c.ch[i].minutes)&&ok;ok=number("seconds"+String(i),c.ch[i].seconds)&&ok;ok=number("low"+String(i),c.ch[i].low)&&ok;ok=number("high"+String(i),c.ch[i].high)&&ok;}}
 if(!ok||!valid(c)){server.send(400,"text/plain","Invalid settings: register must be 40001-40100, enabled registers must be unique, and interval must be positive");return;}
 if(!saveConfig(c)){server.send(500,"text/plain","NVS save failed");return;}
 if(admin){server.send(200,"text/plain","Saved permanently. Restarting ESP32; reconnect to MAGIC.");configRestartPending=true;configRestartMillis=millis();}
 else{for(int i=0;i<3;i++){bool changed=c.ch[i].minutes!=cfg.ch[i].minutes || c.ch[i].seconds!=cfg.ch[i].seconds || c.ch[i].low!=cfg.ch[i].low || c.ch[i].high!=cfg.ch[i].high; if(changed) previousMillis[i]=millis();} Config before=cfg;cfg=c;for(int i=0;i<3;i++)if(before.ch[i].low!=cfg.ch[i].low || before.ch[i].high!=cfg.ch[i].high)generateValue(i);server.send(200,"text/plain","Settings saved permanently");}
}
// ================= HIDDEN OTA PAGE =================
const char otaPage[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport"
content="width=device-width,initial-scale=1">

<title>MAGIC | Firmware Update</title>

<style>
*{box-sizing:border-box}

body{
margin:0;
padding:20px 14px;
font-family:Arial,sans-serif;
background:linear-gradient(145deg,#dcefff,#f5fbff);
color:#16365d;
}

.card{
max-width:460px;
margin:35px auto;
background:white;
padding:28px;
border-radius:20px;
box-shadow:0 10px 30px #15508025;
}

h1{
text-align:center;
color:#0759ad;
font-size:36px;
margin-bottom:5px;
}

.subtitle{
text-align:center;
color:#71849a;
font-size:14px;
margin-bottom:30px;
}

input[type=file]{
width:100%;
padding:15px;
margin:15px 0;
border:2px dashed #90bce4;
border-radius:12px;
background:#f5faff;
}

button{
width:100%;
background:linear-gradient(120deg,#0078dc,#004b9f);
color:white;
border:none;
padding:17px;
border-radius:12px;
font-size:17px;
font-weight:bold;
cursor:pointer;
}

button:disabled{opacity:.5}

.progress{
width:100%;
height:17px;
background:#e4edf6;
border-radius:20px;
overflow:hidden;
margin-top:25px;
}

.bar{
height:100%;
width:0%;
background:linear-gradient(90deg,#008dff,#13c95c);
transition:width .15s;
}

#percent{
text-align:center;
font-weight:bold;
}

#status{
text-align:center;
font-size:14px;
margin-top:18px;
}

.warning{
background:#fff4dd;
padding:14px;
border-radius:10px;
font-size:13px;
margin-top:25px;
line-height:1.6;
}

footer{
text-align:center;
color:#6a8096;
font-size:12px;
margin-top:25px;
}
</style>
</head>

<body>

<div class="card">

<h1>MAGIC</h1>

<p class="subtitle">
ESP32 FIRMWARE UPDATE CENTER
</p>

<h3>Upload New Firmware</h3>

<p>Select your compiled ESP32 firmware file (.bin).</p>

<input type="file" id="firmware" accept=".bin">

<button id="uploadBtn" onclick="uploadFirmware()">
UPLOAD & UPDATE
</button>

<div class="progress">
<div class="bar" id="bar"></div>
</div>

<p id="percent">0%</p>

<p id="status">Ready to upload firmware</p>

<div class="warning">
<b>IMPORTANT</b><br>
Do not disconnect ESP32 power during firmware update.
After successful installation, ESP32 will restart automatically.
</div>

<footer>
2026-2027 &copy; SOURAV<br>
All rights reserved.
</footer>

</div>

<script>

function uploadFirmware(){

const file=document.getElementById("firmware").files[0];
const status=document.getElementById("status");
const btn=document.getElementById("uploadBtn");

if(!file || !file.name.toLowerCase().endsWith(".bin")){
status.textContent="Please select a .bin firmware file";
return;
}

btn.disabled=true;
status.textContent="Uploading firmware...";

const form=new FormData();
form.append("firmware",file,file.name);

const xhr=new XMLHttpRequest();
xhr.open("POST","/ota-upload",true);

xhr.upload.onprogress=function(e){
if(e.lengthComputable){
const p=Math.round(e.loaded*100/e.total);
document.getElementById("bar").style.width=p+"%";
document.getElementById("percent").textContent=p+"%";
}
};

xhr.onload=function(){
if(xhr.status===200){
status.textContent=
"Firmware updated! ESP32 restarting...";
}else{
status.textContent="Update failed: "+xhr.responseText;
btn.disabled=false;
}
};

xhr.onerror=function(){
status.textContent="Upload connection lost";
btn.disabled=false;
};

xhr.send(form);
}

</script>
</body>
</html>
)rawliteral";

// ================= OTA AUTH =================
bool checkOTAAuth(){

if(!server.authenticate(otaUser,otaPassword)){
server.requestAuthentication();
return false;
}

return true;
}

// ================= OTA PAGE =================
void handleOTAPage(){

if(!checkOTAAuth()) return;

server.send_P(200,"text/html",otaPage);
}

// ================= OTA UPLOAD =================
void handleOTAUpload(){

if(!server.authenticate(otaUser,otaPassword)){
return;
}

HTTPUpload& upload=server.upload();

if(upload.status==UPLOAD_FILE_START){

otaSuccess=false;
otaFailed=false;

Serial.println("OTA Upload Started");

if(!Update.begin(UPDATE_SIZE_UNKNOWN)){
otaFailed=true;
Update.printError(Serial);
}

}else if(upload.status==UPLOAD_FILE_WRITE){

if(!otaFailed && !Update.hasError()){

if(Update.write(upload.buf,upload.currentSize)
!=upload.currentSize){

otaFailed=true;
Update.printError(Serial);
}
}

}else if(upload.status==UPLOAD_FILE_END){

if(!otaFailed && Update.end(true)){
otaSuccess=true;
Serial.println("OTA Update Successful");
}else{
otaFailed=true;
Update.printError(Serial);
}

}else if(upload.status==UPLOAD_FILE_ABORTED){

Update.abort();
otaFailed=true;
Serial.println("OTA Upload Aborted");
}
}

// ================= OTA RESULT =================
void handleOTAResult(){

if(!checkOTAAuth()) return;

if(otaSuccess && !otaFailed){

server.send(200,"text/plain",
"Firmware updated successfully");

otaRestartMillis=millis();
otaRestartPending=true;

}else{

server.send(500,"text/plain",
"Firmware update failed");
}
}


void setup(){
 Serial.begin(115200);loadSavedSettings();pinMode(LED_PIN,OUTPUT);digitalWrite(LED_PIN,LOW);pinMode(RS485_EN,OUTPUT);digitalWrite(RS485_EN,LOW);
 Serial2.begin(9600,SERIAL_8N1,RXD2,TXD2);mb.begin(&Serial2,RS485_EN);mb.slave(cfg.slave);
 // Continuous holding-register block: 40001–40100 (PDU 0–99).
 // Unassigned registers stay zero; enabled channels overwrite their own register.
 for(uint16_t addr=0;addr<100;addr++){
  if(!mb.addHreg(addr,0)) Serial.printf("Register %u allocation failed\n",40001U+addr);
 }
 randomSeed(micros());for(int i=0;i<3;i++){generateValue(i);previousMillis[i]=millis();}WiFi.mode(WIFI_AP);WiFi.softAP(apName,apPassword);
 server.on("/",HTTP_GET,[](){server.send_P(200,"text/html",page);});
 server.on("/set",HTTP_GET,[](){if(checkOTAAuth())server.send_P(200,"text/html",page);});
 server.on("/settings",HTTP_GET,handleSettings);
 server.on("/set-values",HTTP_POST,[](){saveRequest(false);});
 server.on("/set-modbus",HTTP_POST,[](){if(checkOTAAuth())saveRequest(true);});
 server.on("/up",HTTP_GET,handleOTAPage);server.on("/ota-upload",HTTP_POST,handleOTAResult,handleOTAUpload);server.begin();
 Serial.println(WiFi.softAPIP());
}
void loop(){
 mb.task();server.handleClient();unsigned long now=millis();
 if(ledBlinking && now-ledStartMillis>=100){digitalWrite(LED_PIN,LOW);ledBlinking=false;}
 for(int i=0;i<3;i++)if(cfg.ch[i].enabled && now-previousMillis[i]>=cfg.ch[i].minutes*60000UL+cfg.ch[i].seconds*1000UL){previousMillis[i]=now;generateValue(i);digitalWrite(LED_PIN,HIGH);ledStartMillis=now;ledBlinking=true;}
 if((configRestartPending && now-configRestartMillis>=1500UL)||(otaRestartPending && now-otaRestartMillis>=1500UL)){Serial.flush();ESP.restart();}
}
