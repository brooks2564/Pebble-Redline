// Redline: phone side. Runs GPS only while the watch is in drive mode.
var MPS_TO_MPH = 2.23694;
var MAX_FIX_AGE = 6000;   // ms before a fix is too old to repeat
var HEARTBEAT = 4000;     // ms between sends when nothing has changed

var watchId = null, timer = null;
var prev = null;          // last accepted fix {lat, lon, t}
var mps = 0, fixAt = 0;   // current speed, and when it was measured
var tripMeters = 0;
var busy = false, lastSent = null, lastSentAt = 0;

function metersBetween(a, b) {
  var r = Math.PI / 180;
  var x = (b.lon - a.lon) * r * Math.cos((a.lat + b.lat) / 2 * r);
  var y = (b.lat - a.lat) * r;
  return Math.sqrt(x * x + y * y) * 6371000;
}

function onFix(pos) {
  var c = pos.coords;
  if (c.accuracy > 50) { return; }
  var now = Date.now();
  var fix = { lat: c.latitude, lon: c.longitude, t: now };
  var dt = prev ? (now - prev.t) / 1000 : 0;
  var s = c.speed;

  if (typeof s !== 'number' || isNaN(s) || s < 0) {
    // This phone gave no speed, so work it out from the distance moved.
    if (!prev) { prev = fix; return; }
    if (dt < 1) { return; }
    var raw = dt < 15 ? metersBetween(prev, fix) / dt : 0;
    s = (mps + raw) / 2;
  }
  if (dt > 0 && dt < 15 && s * MPS_TO_MPH >= 2) { tripMeters += s * dt; }
  prev = fix;
  mps = s;
  fixAt = now;
  push();
}

function push() {
  var now = Date.now();
  if (busy || !fixAt || now - fixAt > MAX_FIX_AGE) { return; }
  var mph = Math.round(mps * MPS_TO_MPH);
  if (mph < 2) { mph = 0; }   // hide GPS jitter when stopped
  if (mph === lastSent && now - lastSentAt < HEARTBEAT) { return; }
  busy = true;
  Pebble.sendAppMessage(
    { SPEED: mph, TRIP: Math.floor(tripMeters / 160.934) },  // tenths of a mile
    function () { busy = false; lastSent = mph; lastSentAt = Date.now(); },
    function () { busy = false; });
}

function start() {
  if (watchId !== null) { return; }
  prev = null; mps = 0; fixAt = 0; tripMeters = 0;
  lastSent = null; lastSentAt = 0; busy = false;
  watchId = navigator.geolocation.watchPosition(onFix,
    function (e) { console.log('GPS error ' + e.code + ': ' + e.message); },
    { enableHighAccuracy: true, maximumAge: 0, timeout: 15000 });
  timer = setInterval(push, 1000);
}

function stop() {
  if (watchId === null) { return; }
  navigator.geolocation.clearWatch(watchId);
  clearInterval(timer);
  watchId = null;
}

Pebble.addEventListener('ready', function () {
  Pebble.sendAppMessage({ READY: 1 });
});

Pebble.addEventListener('appmessage', function (e) {
  if (e.payload.DRIVE === undefined) { return; }
  if (e.payload.DRIVE) { start(); } else { stop(); }
});
