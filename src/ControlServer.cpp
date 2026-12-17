// SPDX-License-Identifier: GPL-3.0-or-later
#include "ControlServer.hpp"
#include "Version.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define CLOSESOCKET closesocket
static const sock_t NO_SOCKET = INVALID_SOCKET;
static const int SEND_FLAGS = 0;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
#define CLOSESOCKET close
static const sock_t NO_SOCKET = -1;
#ifdef MSG_NOSIGNAL
static const int SEND_FLAGS = MSG_NOSIGNAL; // a closed client must not raise SIGPIPE
#else
static const int SEND_FLAGS = 0;
#endif
#endif

namespace rsr200 {

// ---------------------------------------------------------------------------
// SHA-1 and Base64, for the WebSocket handshake (RFC 6455 section 4.2.2)
// ---------------------------------------------------------------------------

std::string sha1(const std::string &data)
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    std::string m = data;
    const uint64_t bits = uint64_t(data.size()) * 8;
    m += char(0x80);
    while (m.size() % 64 != 56) m += char(0);
    for (int i = 7; i >= 0; i--) m += char((bits >> (i * 8)) & 0xFF);
    auto rol = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(uint8_t(m[off + 4 * i])) << 24 | uint32_t(uint8_t(m[off + 4 * i + 1])) << 16 |
                   uint32_t(uint8_t(m[off + 4 * i + 2])) << 8 | uint32_t(uint8_t(m[off + 4 * i + 3]));
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::string out;
    for (uint32_t v : h)
        for (int i = 3; i >= 0; i--) out += char((v >> (i * 8)) & 0xFF);
    return out;
}

std::string base64(const std::string &data)
{
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        uint32_t v = uint32_t(uint8_t(data[i])) << 16 | uint32_t(uint8_t(data[i + 1])) << 8 | uint8_t(data[i + 2]);
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
    }
    if (i + 1 == data.size()) {
        uint32_t v = uint32_t(uint8_t(data[i])) << 16;
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == data.size()) {
        uint32_t v = uint32_t(uint8_t(data[i])) << 16 | uint32_t(uint8_t(data[i + 1])) << 8;
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += '=';
    }
    return out;
}

// ---------------------------------------------------------------------------
// Receiver keys
// ---------------------------------------------------------------------------

const std::vector<std::string> &receiverProfileKeys()
{
    // Not the ADC clock, sample width or auto clock: the program's sample rate sets those.
    static const std::vector<std::string> keys = {"gps_control", "iq_swap", "input1", "input2", "dsp_mode", "div_magnitude",
                                                  "div_phase", "ant1", "ant2", "rla4_dir1", "rla4_dir2", "gain1", "gain2",
                                                  "vhf_preamp", "auto_att_hold", "auto_att"};
    return keys;
}

const std::vector<std::string> &receiverControlKeys()
{
    static const std::vector<std::string> keys = {"antenna", "input1", "input2", "dsp_mode", "div_magnitude",
                                                  "div_phase", "ant1", "ant2", "rla4_dir1", "rla4_dir2",
                                                  "gain1", "gain2", "vhf_preamp", "auto_att", "auto_att_hold",
                                                  "adc_clock", "auto_clock", "gps_control", "bits", "iq_swap"};
    return keys;
}

Args receiverControlState(Receiver &rx)
{
    Args s;
    char b[64];
    std::snprintf(b, sizeof(b), "%04u", unsigned(rx.serial()));
    s["serial"] = b;
    s["firmware"] = rx.firmwareText();
    s["driver_version"] = RSR200_VERSION;
    for (const auto &k : receiverControlKeys()) {
        try {
            s[k] = k == "antenna" ? rx.antenna() : rx.readSetting(k);
        } catch (const std::exception &) {
        }
    }
    std::snprintf(b, sizeof(b), "%.0f", rx.frequency());
    s["frequency"] = b;
    std::snprintf(b, sizeof(b), "%.0f", rx.sampleRate());
    s["sample_rate"] = b;
    s["rate_actual"] = b;
    std::snprintf(b, sizeof(b), "%+d", int(std::lround(rx.gain())));
    s["att"] = b;
    for (const char *k : {"temperature", "gps_correction", "gps_locked", "overload", "overload1", "overload2", "auto_att_active",
                          "level", "packets", "decimation", "channels"})
        s[k] = rx.readSensor(k);
    s["packets_lost"] = rx.readSensor("lost_packets");
    s["packets_dropped"] = rx.readSensor("dropped_packets");
    // The USB transport describes itself as "USB ..."; a LAN one as "LAN <address>[:port]".
    const std::string c = rx.connection();
    if (c.compare(0, 4, "LAN ") == 0) {
        s["link"] = "lan";
        std::string a = c.substr(4);
        s["address"] = a.substr(0, a.find_first_of(" :"));
    } else {
        s["link"] = "usb";
        s["address"] = "";
    }
    return s;
}

std::string receiverControlSet(Receiver &rx, const std::string &key, const std::string &value)
{
    if (key == "packets_reset") {
        rx.resetCounters();
        return "";
    }
    const auto &keys = receiverControlKeys();
    if (std::find(keys.begin(), keys.end(), key) == keys.end()) return "not writable";
    if (value.empty()) return "no value";
    try {
        if (key == "antenna") rx.setAntenna(value);
        else rx.writeSetting(key, value);
    } catch (const std::exception &e) {
        std::string m = e.what();
        if (m.compare(0, 8, "RSR200: ") == 0) m = m.substr(8);
        return m;
    }
    return "";
}

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------

namespace {

const char *BUILTIN_PAGE = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>RSR200 control</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
body{font:14px system-ui,sans-serif;margin:16px;max-width:560px;color:#222;background:#fafafa}
h1{font-size:18px;margin:0 0 4px}#st{color:#666;margin-bottom:12px}
fieldset{border:1px solid #ddd;border-radius:8px;margin:0 0 12px;padding:8px 12px}
button{padding:6px 14px;margin:2px;border:1px solid #bbb;border-radius:6px;background:#fff;cursor:pointer}
button.on{background:#2563eb;color:#fff;border-color:#2563eb}
input[type=range]{width:100%}label{display:block;margin-top:6px}
.off fieldset{opacity:.45;pointer-events:none}
#prof input[type=text],#pname{padding:5px;border:1px solid #bbb;border-radius:6px;width:150px}select{padding:5px;min-width:150px}
table{border-collapse:collapse;font:12px monospace}td{padding:1px 8px 1px 0}
#info{font:13px system-ui,sans-serif}#info td:first-child{color:#666}
#log{font:11px monospace;height:160px;overflow:auto;margin:0;white-space:pre-wrap}
</style></head><body>
<h1>RSR200 control</h1><div id="st">connecting...</div>
<div id="ui">
<fieldset><legend>Antenna</legend>
<button data-k="antenna" data-v="HF1">HF1</button><button data-k="antenna" data-v="HF2">HF2</button><button data-k="antenna" data-v="VHF">VHF</button>
<label>Antenna power / RLA4 (channel 1)</label>
<button data-k="ant1" data-v="off">off</button><button data-k="ant1" data-v="12v">+12 V</button><button data-k="ant1" data-v="rla4">RLA4</button>
<label>RLA4 direction 1: <span id="v_rla4_dir1"></span>&deg;</label><input type="range" min="0" max="180" step="1" data-k="rla4_dir1">
</fieldset>
<fieldset><legend>Diversity (HF1 + HF2)</legend>
<button data-k="dsp_mode" data-v="parallel">off</button><button data-k="dsp_mode" data-v="diversity">on</button>
<label>Mix level: <span id="v_div_magnitude"></span></label><input type="range" min="0" max="8" step="0.01" data-k="div_magnitude">
<label>Phase: <span id="v_div_phase"></span>&deg;</label><input type="range" min="-180" max="180" step="1" data-k="div_phase">
<label>Output level: <span id="v_level"></span> dBFS</label>
</fieldset>
</div>
<fieldset id="prof"><legend>Profile</legend>
<select id="plist"></select> <button id="pload">Load</button> <span id="pstate"></span><br>
<input id="pname" placeholder="name" maxlength="40"> <button id="psave">Save</button> <button id="pren">Rename to</button> <button id="pdel">Delete</button><br>
<label><input type="checkbox" id="pstart"> Load the selected profile when the program starts</label>
</fieldset>
<fieldset><legend>Status</legend><table id="info"></table></fieldset>
<fieldset><legend>Log</legend><pre id="log"></pre></fieldset>
<details><summary>All values</summary><table id="all"></table></details>
<script>
var s={},ws,ui=document.getElementById('ui'),logs=[];
function esc(v){return String(v).replace(/[&<>"]/g,function(c){return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]})}
function mhz(v){return v?(v/1e6).toFixed(6).replace(/0+$/,'').replace(/\.$/,'')+' MHz':'-'}
function msps(v){return v?(v/1e6).toFixed(6)+' MSps':'-'}
var INFO=[['Program',function(){return s.client?s.client+' connected':'no client'+(s.listen?', waiting on '+s.listen:'')}],
 ['Frequency',function(){return mhz(+s.frequency)}],
 ['Sample rate',function(){return s.rate_requested?msps(+s.rate_requested)+(s.resampling=='true'?' (RSR200 '+msps(+s.sample_rate)+', resampled)':''):msps(+s.sample_rate)}],
 ['ADC clock',function(){return s.adc_clock?s.adc_clock+' MHz / '+(s.decimation||'?')+', '+(s.bits||'?')+' bit, '+(s.channels||'?')+' channel'+(s.channels=='2'?'s':''):'-'}],
 ['Packets',function(){return (s.packets||'0')+' received, '+(s.packets_lost||'0')+' lost, '+(s.packets_dropped||'0')+' dropped'}],
 ['Gain',function(){return s.client_gain?s.client_gain+' dB \u2192 ATT '+s.att+' dB':(s.att?'ATT '+s.att+' dB':'-')}],
 ['Digital gain',function(){return (s.digital_gain=='auto'?'auto, ':'')+(s.digital_gain_db||'-')+' dB'}],
 ['Input',function(){return (s.antenna||'-')+(s.auto_input=='true'?' (follows frequency)':'')+(s.vhf_preamp=='true'?', VHF preamp':'')}],
 ['Level',function(){return s.level?s.level+' dBFS':'-'}],
 ['Overload',function(){return s.overload=='true'?'YES':'no'}],
 ['Temperature',function(){return s.temperature?s.temperature+' \u00b0C':'-'}],
 ['GPS',function(){return s.gps_locked=='true'?'locked, correction '+s.gps_correction:'no GPS lock'}],
 ['RSR200',function(){return 'serial '+(s.serial||'?')+', firmware '+(s.firmware||'?')+', '+(s.link||'')+', driver '+(s.driver_version||'?')}]];
function send(t){if(ws&&ws.readyState==1)ws.send(t)}
document.querySelectorAll('button[data-k]').forEach(function(b){b.onclick=function(){send('set '+b.dataset.k+'='+b.dataset.v)}});
document.querySelectorAll('input[data-k]').forEach(function(r){r.oninput=function(){send('set '+r.dataset.k+'='+r.value)}});
var $=function(i){return document.getElementById(i)};
$('pload').onclick=function(){if($('plist').value)send('set profile='+$('plist').value)};
$('psave').onclick=function(){var n=$('pname').value.trim()||$('plist').value;if(n)send('set profile_save='+n)};
$('pren').onclick=function(){var n=$('pname').value.trim();if(n&&$('plist').value)send('set profile_rename='+$('plist').value+'|'+n)};
$('pdel').onclick=function(){if($('plist').value&&confirm('Delete profile '+$('plist').value+'?'))send('set profile_delete='+$('plist').value)};
$('pstart').onchange=function(){send('set profile_startup='+($('pstart').checked?$('plist').value:''))};
$('plist').onchange=function(){$('pstart').checked=($('plist').value.toLowerCase()==(s.profile_startup||'').toLowerCase())};
function show(){
 document.querySelectorAll('button[data-k]').forEach(function(b){b.className=s[b.dataset.k]==b.dataset.v?'on':''});
 document.querySelectorAll('input[data-k]').forEach(function(r){if(document.activeElement!==r&&s[r.dataset.k]!==undefined)r.value=s[r.dataset.k]});
 ['rla4_dir1','div_magnitude','div_phase','level'].forEach(function(k){var e=document.getElementById('v_'+k);if(e)e.textContent=s[k]||'-'});
 var ext=s.control=='external';ui.className=ext?'':'off';
 document.getElementById('st').textContent=(s.host||'?')+' \u00b7 RSR200 '+(s.serial||'')+' \u00b7 '+(s.link||'')+' \u00b7 '+(ext?'control: this panel':'control: '+(s.host||'host')+' (panel disabled)');
 var pl=$('plist'),names=s.profiles?s.profiles.split('|'):[],cur=pl.value;
 if(pl.dataset.n!==s.profiles){pl.innerHTML='';names.forEach(function(n){var o=document.createElement('option');o.textContent=n;pl.appendChild(o)});pl.dataset.n=s.profiles;pl.value=s.profile&&names.indexOf(s.profile)>=0?s.profile:(names.indexOf(cur)>=0?cur:(names[0]||''))}
 $('prof').style.display=s.profiles===undefined?'none':'';
 $('pstate').textContent=s.profile?'active: '+s.profile+(s.profile_dirty=='true'?' (changed)':''):'no profile active';
 if(document.activeElement!==$('pstart'))$('pstart').checked=!!pl.value&&pl.value.toLowerCase()==(s.profile_startup||'').toLowerCase();
 var t='';INFO.forEach(function(r){t+='<tr><td>'+r[0]+'</td><td>'+esc(r[1]())+'</td></tr>'});document.getElementById('info').innerHTML=t;
 var h='';Object.keys(s).sort().forEach(function(k){h+='<tr><td>'+esc(k)+'</td><td>'+esc(s[k])+'</td></tr>'});document.getElementById('all').innerHTML=h;
}
function connect(){
 ws=new WebSocket('ws://'+location.host+'/ws');
 ws.onmessage=function(e){e.data.split('\n').forEach(function(l){
  var m=/^RSR200 \d+ (.*)$/.exec(l);if(m){m[1].split(' ').forEach(function(p){var i=p.indexOf('=');if(i>0)s[p.slice(0,i)]=p.slice(i+1)})}
  if(l.indexOf('state ')==0){var p=l.slice(6),i=p.indexOf('=');s[p.slice(0,i)]=p.slice(i+1)}
  if(l.indexOf('log ')==0){logs.push(l.slice(4));if(logs.length>200)logs.shift();var g=document.getElementById('log'),end=g.scrollTop+g.clientHeight>=g.scrollHeight-4;g.textContent=logs.join('\n');if(end)g.scrollTop=g.scrollHeight}
  if(l.indexOf('error ')==0)document.getElementById('st').textContent=l;});show()};
 ws.onopen=function(){logs=[]};ws.onclose=function(){document.getElementById('st').textContent='not connected, retrying...';ui.className='off';setTimeout(connect,2000)};
}
connect();
</script></body></html>
)HTML";

bool waitReadable(sock_t s, int ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return ::select(int(s + 1), &set, nullptr, nullptr, &tv) > 0;
}

bool sendRaw(sock_t s, const char *p, size_t n)
{
    while (n > 0) {
        int sent = ::send(s, p, int(std::min<size_t>(n, 1 << 20)), SEND_FLAGS);
        if (sent <= 0) return false;
        p += sent;
        n -= size_t(sent);
    }
    return true;
}

bool recvRaw(sock_t s, char *p, size_t n)
{
    while (n > 0) {
        int got = ::recv(s, p, int(n), 0);
        if (got <= 0) return false;
        p += got;
        n -= size_t(got);
    }
    return true;
}

std::string lower(std::string v)
{
    for (auto &ch : v) ch = char(std::tolower(uint8_t(ch)));
    return v;
}

std::string trim(const std::string &v)
{
    size_t a = v.find_first_not_of(" \t\r\n"), b = v.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
}

// Only a name that cannot be another site's: localhost or an IP address.
// Keeps web pages elsewhere from reaching the port through DNS rebinding.
bool localHostName(std::string h)
{
    h = lower(h);
    if (!h.empty() && h[0] == '[') return h.find(']') != std::string::npos; // [IPv6]:port
    h = h.substr(0, h.find(':'));
    if (h == "localhost") return true;
    if (h.empty()) return false;
    return h.find_first_not_of("0123456789.") == std::string::npos;
}

const char *contentType(const std::string &path)
{
    std::string ext = lower(path.substr(path.find_last_of('.') == std::string::npos ? path.size() : path.find_last_of('.')));
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json") return "application/json";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".ico") return "image/x-icon";
    if (ext == ".woff2") return "font/woff2";
    return "application/octet-stream";
}

} // namespace

struct ControlServer::Client {
    sock_t sock = NO_SOCKET;
    bool ws = false;
    std::mutex sendMutex;
    std::atomic<bool> alive{true};
    std::string peer;
};

ControlServer::ControlServer(Host host, LogFunction log) : _host(std::move(host)), _log(std::move(log)) {}

ControlServer::~ControlServer() { stop(); }

void ControlServer::setWebRoot(const std::string &dir)
{
    std::lock_guard<std::mutex> lock(_webMutex);
    _webRoot = dir;
}

bool ControlServer::start(const std::string &address, int port, std::string &error)
{
    stop();
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        error = "WSAStartup failed";
        return false;
    }
#endif
    sock_t l = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (l == NO_SOCKET) {
        error = "socket() failed";
        return false;
    }
#ifndef _WIN32
    int yes = 1; // on Windows SO_REUSEADDR would let two servers share the port
    ::setsockopt(l, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&yes), sizeof(yes));
#endif
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    if (::inet_pton(AF_INET, address.c_str(), &addr.sin_addr) != 1) {
        CLOSESOCKET(l);
        error = "invalid address " + address;
        return false;
    }
    if (::bind(l, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || ::listen(l, 8) != 0) {
        CLOSESOCKET(l);
        error = "cannot listen on " + address + ":" + std::to_string(port) + " (port in use?)";
        return false;
    }
    socklen_t len = sizeof(addr);
    ::getsockname(l, reinterpret_cast<sockaddr *>(&addr), &len);
    _port = ntohs(addr.sin_port);
    _listener = intptr_t(l);
    _run = true;
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        _activeProfile = _host.loadedProfile;
        _cfgReadAt = std::chrono::steady_clock::time_point();
        _last = currentState();
        if (!_activeProfile.empty()) snapshotProfile(_last);
        _last = currentState();
    }
    _acceptThread = std::thread(&ControlServer::acceptLoop, this);
    _pushThread = std::thread(&ControlServer::pushLoop, this);
    return true;
}

void ControlServer::stop()
{
    if (!_run.exchange(false)) return;
    if (_acceptThread.joinable()) _acceptThread.join();
    if (_pushThread.joinable()) _pushThread.join();
    CLOSESOCKET(sock_t(_listener));
    _listener = -1;
    // Wake the client threads and wait until they have finished
    for (int i = 0; _activeClients > 0 && i < 200; i++) {
        {
            std::lock_guard<std::mutex> lock(_clientsMutex);
            for (auto &c : _clients) {
#ifdef _WIN32
                ::shutdown(c->sock, SD_BOTH);
#else
                ::shutdown(c->sock, SHUT_RDWR);
#endif
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
#ifdef _WIN32
    WSACleanup();
#endif
}

void ControlServer::changed() { _changed = true; }

void ControlServer::log(const std::string &text)
{
    std::string line = "log " + text;
    for (auto &ch : line)
        if (ch == '\n' || ch == '\r') ch = ' ';
    {
        std::lock_guard<std::mutex> lock(_logMutex);
        _logHistory.push_back(line);
        while (_logHistory.size() > 200) _logHistory.pop_front();
    }
    if (_run) broadcast({line});
}

Args ControlServer::currentState()
{
    Args s;
    try {
        s = _host.state();
    } catch (const std::exception &e) {
        if (_log) _log(LOG_WARNING, std::string("control port: ") + e.what());
    }
    if (!s.count("control")) s["control"] = "external";
    if (!_host.configPath.empty()) {
        const ConfigFile &cfg = profileFile(false);
        std::string names;
        for (const auto &p : cfg.profiles) names += (names.empty() ? "" : "|") + p;
        s["profiles"] = names;
        s["profile"] = _activeProfile;
        s["profile_startup"] = cfg.startupProfile;
        bool dirty = false;
        if (!_activeProfile.empty())
            for (const auto &kv : _profileSnapshot) {
                auto it = s.find(kv.first);
                if (it != s.end() && it->second != kv.second) dirty = true;
            }
        s["profile_dirty"] = dirty ? "true" : "false";
    }
    return s;
}

const ConfigFile &ControlServer::profileFile(bool reload)
{
    // Re-read at most every 2 s: someone may edit the file in Notepad
    auto now = std::chrono::steady_clock::now();
    if (reload || now - _cfgReadAt > std::chrono::seconds(2)) {
        _cfg = loadConfig(_host.configPath, _host.section);
        _cfgReadAt = now;
    }
    return _cfg;
}

void ControlServer::snapshotProfile(const Args &hostState)
{
    _profileSnapshot.clear();
    for (const auto &k : _host.profileKeys) {
        auto it = hostState.find(k);
        if (it != hostState.end()) _profileSnapshot[k] = it->second;
    }
}

std::string ControlServer::applyProfile(const std::string &name)
{
    ConfigValues values;
    std::string real;
    if (!findProfile(profileFile(true), name, values, &real)) return "no profile " + name;
    // "antenna" first (it may change dsp_mode and input2), then the profile keys
    // in their order, then anything else written by hand
    std::vector<std::string> order;
    if (values.count("antenna")) order.push_back("antenna");
    for (const auto &k : _host.profileKeys)
        if (values.count(k) && k != "antenna") order.push_back(k);
    for (const auto &kv : values)
        if (std::find(order.begin(), order.end(), kv.first) == order.end()) order.push_back(kv.first);
    std::string firstError;
    for (const auto &k : order) {
        std::string e = _host.set ? _host.set(k, values[k]) : std::string("not writable");
        if (!e.empty() && firstError.empty()) firstError = k + ": " + e;
    }
    _activeProfile = real;
    Args s;
    try {
        s = _host.state();
    } catch (const std::exception &) {
    }
    snapshotProfile(s);
    if (_log) _log(LOG_INFO, "profile \"" + real + "\" loaded" + (firstError.empty() ? "" : " (" + firstError + ")"));
    return firstError;
}

std::string ControlServer::setProfile(const std::string &key, const std::string &value, bool &handled)
{
    handled = key == "profile" || key == "profile_save" || key == "profile_delete" || key == "profile_rename" ||
              key == "profile_startup";
    if (!handled) return "";
    if (_host.configPath.empty()) return "no settings file, so no profiles";
    if (key == "profile") return applyProfile(value);

    std::string text, err;
    readConfigText(_host.configPath, text); // a missing file is created
    const ConfigFile &cfg = profileFile(true);
    ConfigValues dummy;
    std::string real;
    if (key == "profile_save") {
        std::string bad = checkProfileName(value);
        if (!bad.empty()) return bad;
        if (findProfile(cfg, value, dummy, &real) && real != value) text = removeProfileSection(text, real); // new spelling
        Args s = _host.state();
        ConfigValues save;
        for (const auto &k : _host.profileKeys) {
            auto it = s.find(k);
            if (it != s.end() && !it->second.empty()) save[k] = it->second;
        }
        if (!writeConfigText(_host.configPath, setProfileSection(text, value, save), err)) return err;
        _activeProfile = value;
        snapshotProfile(s);
        if (_log) _log(LOG_INFO, "profile \"" + value + "\" saved in " + _host.configPath);
    } else if (key == "profile_delete") {
        if (!findProfile(cfg, value, dummy, &real)) return "no profile " + value;
        if (!writeConfigText(_host.configPath, removeProfileSection(text, real), err)) return err;
        if (lower(_activeProfile) == lower(real)) _activeProfile.clear();
        if (_log) _log(LOG_INFO, "profile \"" + real + "\" deleted");
    } else if (key == "profile_rename") {
        size_t bar = value.find('|');
        if (bar == std::string::npos) return "old|new expected";
        const std::string from = trim(value.substr(0, bar)), to = trim(value.substr(bar + 1));
        if (!findProfile(cfg, from, dummy, &real)) return "no profile " + from;
        std::string bad = checkProfileName(to);
        if (!bad.empty()) return bad;
        if (lower(from) != lower(to) && findProfile(cfg, to, dummy)) return "profile " + to + " exists already";
        if (!writeConfigText(_host.configPath, renameProfileSection(text, real, to), err)) return err;
        if (lower(_activeProfile) == lower(real)) _activeProfile = to;
        if (_log) _log(LOG_INFO, "profile \"" + real + "\" renamed to \"" + to + "\"");
    } else { // profile_startup
        if (!value.empty() && !findProfile(cfg, value, dummy, &real)) return "no profile " + value;
        if (_host.section.empty()) return "no program section";
        if (!writeConfigText(_host.configPath, setSectionKey(text, _host.section, "profile", real), err)) return err;
        if (_log) _log(LOG_INFO, real.empty() ? "no profile at start in [" + _host.section + "]" : "profile \"" + real + "\" loads at start in [" + _host.section + "]");
    }
    profileFile(true);
    return "";
}

std::string ControlServer::greeting() const
{
    return "RSR200 " + std::to_string(CONTROL_PROTOCOL_VERSION) + " host=" + _host.name + " version=" + RSR200_VERSION;
}

void ControlServer::acceptLoop()
{
    const sock_t l = sock_t(_listener);
    while (_run) {
        if (!waitReadable(l, 250)) continue;
        sockaddr_in peer;
        socklen_t peerLen = sizeof(peer);
        sock_t s = ::accept(l, reinterpret_cast<sockaddr *>(&peer), &peerLen);
        if (s == NO_SOCKET) continue;
        int yes = 1;
        ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&yes), sizeof(yes));
        auto c = std::make_shared<Client>();
        c->sock = s;
        char text[64] = "?";
        ::inet_ntop(AF_INET, &peer.sin_addr, text, sizeof(text));
        c->peer = text;
        _activeClients++;
        std::thread([this, c] {
            serve(c);
            _activeClients--;
        }).detach();
    }
}

void ControlServer::pushLoop()
{
    int ticks = 0;
    while (_run) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!_changed.exchange(false) && ++ticks < 5) continue;
        ticks = 0;
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            Args now = currentState();
            for (const auto &kv : now) {
                auto it = _last.find(kv.first);
                if (it == _last.end() || it->second != kv.second) lines.push_back("state " + kv.first + "=" + kv.second);
            }
            _last.swap(now);
        }
        if (!lines.empty()) broadcast(lines);
    }
}

void ControlServer::sendLine(Client &c, const std::string &line)
{
    std::lock_guard<std::mutex> lock(c.sendMutex);
    if (!c.alive) return;
    bool ok;
    if (c.ws) {
        std::string f(1, char(0x81)); // FIN, text
        const size_t n = line.size();
        if (n < 126) f += char(n);
        else if (n < 65536) { f += char(126); f += char(n >> 8); f += char(n & 0xFF); }
        else { f += char(127); for (int i = 7; i >= 0; i--) f += char((uint64_t(n) >> (8 * i)) & 0xFF); }
        f += line;
        ok = sendRaw(c.sock, f.data(), f.size());
    } else {
        std::string l = line + "\n";
        ok = sendRaw(c.sock, l.data(), l.size());
    }
    if (!ok) c.alive = false;
}

void ControlServer::broadcast(const std::vector<std::string> &lines)
{
    std::vector<std::shared_ptr<Client>> clients;
    {
        std::lock_guard<std::mutex> lock(_clientsMutex);
        clients = _clients;
    }
    for (auto &c : clients)
        for (const auto &l : lines) sendLine(*c, l);
}

void ControlServer::handleLine(Client &c, const std::string &raw)
{
    const std::string line = trim(raw);
    if (line.empty()) return;
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    cmd = lower(cmd);
    std::vector<std::string> words;
    for (std::string w; in >> w;) words.push_back(w);
    // "set key=value with spaces": one pair takes the rest of the line, so
    // names such as profile names may contain spaces.
    if (cmd == "set" && words.size() > 1 && words[1].find('=') == std::string::npos) {
        std::string rest = trim(line.substr(line.find(words[0])));
        words.assign(1, rest);
    }

    if (cmd == "get") {
        Args s;
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            s = currentState();
        }
        if (words.empty()) {
            for (const auto &kv : s) sendLine(c, "state " + kv.first + "=" + kv.second);
        } else {
            for (const auto &k : words) {
                auto it = s.find(k);
                if (it == s.end()) {
                    sendLine(c, "error unknown key " + k);
                    return;
                }
                sendLine(c, "state " + k + "=" + it->second);
            }
        }
        sendLine(c, "ok");
    } else if (cmd == "set") {
        if (words.empty()) {
            sendLine(c, "error set needs key=value");
            return;
        }
        std::string err;
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            Args s = currentState();
            if (s["control"] != "external") {
                err = "control=" + s["control"];
            } else {
                for (const auto &w : words) {
                    size_t eq = w.find('=');
                    if (eq == std::string::npos || eq == 0) { err = "expected key=value: " + w; break; }
                    const std::string k = w.substr(0, eq), v = w.substr(eq + 1);
                    if (k == "control") { err = "control: read-only, set it in the program"; break; }
                    bool profileKey = false;
                    std::string e;
                    try {
                        e = setProfile(k, v, profileKey);
                        if (!profileKey) e = _host.set ? _host.set(k, v) : std::string("not writable");
                    } catch (const std::exception &ex) {
                        e = ex.what();
                    }
                    if (!e.empty()) { err = k + ": " + e; break; }
                    if (_log) _log(LOG_INFO, "control port " + c.peer + ": " + k + "=" + v);
                }
            }
        }
        sendLine(c, err.empty() ? "ok" : "error " + err);
        changed();
    } else if (cmd == "ping") {
        sendLine(c, "pong");
    } else if (cmd == "help") {
        sendLine(c, "info commands: get [key ...] | set key=value [key=value ...] | ping | quit");
        sendLine(c, "ok");
    } else if (cmd == "quit" || cmd == "exit") {
        c.alive = false;
    } else {
        sendLine(c, "error unknown command " + cmd + " (help lists them)");
    }
}

void ControlServer::serve(std::shared_ptr<Client> c)
{
    // A browser speaks first ("GET ..."); a raw client waits for the greeting.
    std::string pending;
    if (waitReadable(c->sock, 300)) {
        char buf[4096];
        int got = ::recv(c->sock, buf, sizeof(buf), 0);
        if (got <= 0) {
            CLOSESOCKET(c->sock);
            return;
        }
        pending.assign(buf, size_t(got));
    }
    if (pending.compare(0, 4, "GET ") == 0 || pending.compare(0, 5, "HEAD ") == 0) {
        while (pending.find("\r\n\r\n") == std::string::npos && pending.size() < 16384 && waitReadable(c->sock, 2000)) {
            char buf[4096];
            int got = ::recv(c->sock, buf, sizeof(buf), 0);
            if (got <= 0) break;
            pending.append(buf, size_t(got));
        }
        serveHttp(c, pending);
        if (!c->ws) {
            CLOSESOCKET(c->sock);
            return;
        }
        pending.clear();
    }

    sendLine(*c, greeting());
    {
        std::lock_guard<std::mutex> lock(_clientsMutex);
        _clients.push_back(c);
    }
    {
        Args s;
        {
            std::lock_guard<std::mutex> lock(_stateMutex);
            s = currentState();
        }
        for (const auto &kv : s) sendLine(*c, "state " + kv.first + "=" + kv.second);
    }
    {
        std::deque<std::string> history;
        {
            std::lock_guard<std::mutex> lock(_logMutex);
            history = _logHistory;
        }
        for (const auto &l : history) sendLine(*c, l);
    }

    if (!c->ws) {
        std::string buf = pending;
        while (c->alive && _run) {
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                std::string l = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                handleLine(*c, l);
            }
            if (buf.size() > 65536) break;
            char tmp[4096];
            int got = ::recv(c->sock, tmp, sizeof(tmp), 0);
            if (got <= 0) break;
            buf.append(tmp, size_t(got));
        }
    } else {
        std::string message;
        while (c->alive && _run) {
            uint8_t h[2];
            if (!recvRaw(c->sock, reinterpret_cast<char *>(h), 2)) break;
            const bool fin = h[0] & 0x80, masked = h[1] & 0x80;
            const int op = h[0] & 0x0F;
            uint64_t n = h[1] & 0x7F;
            if (n == 126) {
                uint8_t e[2];
                if (!recvRaw(c->sock, reinterpret_cast<char *>(e), 2)) break;
                n = uint64_t(e[0]) << 8 | e[1];
            } else if (n == 127) {
                uint8_t e[8];
                if (!recvRaw(c->sock, reinterpret_cast<char *>(e), 8)) break;
                n = 0;
                for (int i = 0; i < 8; i++) n = n << 8 | e[i];
            }
            if (n > 65536 || !masked) break; // clients must mask (RFC 6455 5.1)
            uint8_t mask[4];
            if (!recvRaw(c->sock, reinterpret_cast<char *>(mask), 4)) break;
            std::string p(size_t(n), '\0');
            if (n > 0 && !recvRaw(c->sock, &p[0], size_t(n))) break;
            for (size_t i = 0; i < p.size(); i++) p[i] = char(p[i] ^ mask[i % 4]);
            if (op == 0x8) { // close
                std::lock_guard<std::mutex> lock(c->sendMutex);
                const char close[2] = {char(0x88), 0};
                sendRaw(c->sock, close, 2);
                break;
            }
            if (op == 0x9) { // ping -> pong
                std::lock_guard<std::mutex> lock(c->sendMutex);
                std::string f(1, char(0x8A));
                f += char(std::min<size_t>(p.size(), 125));
                f += p.substr(0, 125);
                sendRaw(c->sock, f.data(), f.size());
                continue;
            }
            if (op == 0x1 || op == 0x0) {
                message += p;
                if (message.size() > 65536) break;
                if (!fin) continue;
                std::istringstream lines(message);
                for (std::string l; std::getline(lines, l);) handleLine(*c, l);
                message.clear();
            }
        }
    }

    c->alive = false;
    {
        std::lock_guard<std::mutex> lock(_clientsMutex);
        _clients.erase(std::remove(_clients.begin(), _clients.end(), c), _clients.end());
    }
    std::lock_guard<std::mutex> lock(c->sendMutex);
    CLOSESOCKET(c->sock);
}

void ControlServer::serveHttp(std::shared_ptr<Client> c, const std::string &request)
{
    std::istringstream in(request);
    std::string method, target, version;
    in >> method >> target >> version;
    std::map<std::string, std::string> headers;
    std::string line;
    std::getline(in, line);
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty()) break;
        size_t colon = line.find(':');
        if (colon != std::string::npos) headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    auto reply = [&](const std::string &status, const std::string &type, const std::string &body) {
        std::string r = "HTTP/1.1 " + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) +
                        "\r\nCache-Control: no-cache\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n";
        if (method != "HEAD") r += body;
        sendRaw(c->sock, r.data(), r.size());
    };

    if (!localHostName(headers["host"])) {
        reply("403 Forbidden", "text/plain", "Open the panel as http://127.0.0.1:" + std::to_string(_port) + "/\n");
        return;
    }
    std::string path = target.substr(0, target.find('?'));

    if (path == "/ws") {
        const std::string origin = headers["origin"];
        if (!origin.empty()) {
            std::string o = lower(origin);
            bool ok = o.compare(0, 7, "http://") == 0 && localHostName(o.substr(7));
            if (!ok) {
                reply("403 Forbidden", "text/plain", "WebSocket only from pages on this computer\n");
                if (_log) _log(LOG_WARNING, "control port: WebSocket from " + origin + " refused");
                return;
            }
        }
        const std::string key = headers["sec-websocket-key"];
        if (lower(headers["upgrade"]) != "websocket" || key.empty()) {
            reply("400 Bad Request", "text/plain", "WebSocket upgrade expected\n");
            return;
        }
        const std::string accept = base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
        std::string r = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n";
        if (sendRaw(c->sock, r.data(), r.size())) c->ws = true;
        return;
    }

    if (path == "/" || path.empty()) path = "/index.html";
    std::string root;
    {
        std::lock_guard<std::mutex> lock(_webMutex);
        root = _webRoot;
    }
    const bool safe = path.find("..") == std::string::npos && path.find('\\') == std::string::npos && path.find(':') == std::string::npos;
    if (!root.empty() && safe) {
        std::ifstream f(root + path, std::ios::binary);
        if (f) {
            std::ostringstream body;
            body << f.rdbuf();
            reply("200 OK", contentType(path), body.str());
            return;
        }
    }
    if (path == "/index.html") {
        reply("200 OK", "text/html; charset=utf-8", BUILTIN_PAGE);
        return;
    }
    reply("404 Not Found", "text/plain", "not found\n");
}

} // namespace rsr200
