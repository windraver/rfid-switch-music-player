#pragma once

// Embedded single-page mobile & desktop Web Manager for YotoSwitch
inline constexpr const char* kWebUiHtml = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>YotoSwitch Manager</title>
<style>
  :root {
    --bg: #FAF6F0;
    --surface: #FFFFFF;
    --ink: #222633;
    --muted: #6C7283;
    --accent: #FF6B42;
    --accent-dark: #E0532C;
    --cyan: #1EA8D8;
    --green: #38B36C;
    --border: #EAE2D7;
    --radius: 16px;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0; font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: var(--bg); color: var(--ink); line-height: 1.45;
  }
  header {
    background: linear-gradient(135deg, #FF7043, #FF5252);
    color: #fff; padding: 18px 20px; display: flex; align-items: center; justify-content: space-between;
    flex-wrap: wrap; gap: 10px; box-shadow: 0 4px 16px rgba(255,107,66,.25);
  }
  .brand { display: flex; align-items: center; gap: 12px; }
  .brand-badge {
    width: 42px; height: 42px; border-radius: 12px; background: #FFF8F0; color: #FF6B42;
    display: grid; place-items: center; font-weight: 900; font-size: 20px;
  }
  .brand h1 { margin: 0; font-size: 20px; letter-spacing: -.3px; }
  .brand small { opacity: .9; font-size: 12px; display: block; }
  .pill {
    background: rgba(255,255,255,.22); padding: 6px 12px; border-radius: 999px;
    font-size: 13px; font-weight: 600; backdrop-filter: blur(4px);
  }
  .tabs {
    display: flex; gap: 8px; padding: 14px 16px 0; max-width: 1040px; margin: 0 auto;
    overflow-x: auto;
  }
  .tab {
    border: 0; background: #EFE8DE; color: var(--ink); padding: 10px 18px; border-radius: 12px 12px 0 0;
    font-weight: 700; cursor: pointer; font-size: 14px; white-space: nowrap;
  }
  .tab.active { background: var(--surface); color: var(--accent); box-shadow: 0 -2px 8px rgba(0,0,0,.04); }
  main {
    max-width: 1040px; margin: 0 auto 40px; padding: 20px 16px;
    background: var(--surface); border-radius: 0 16px 16px 16px;
    box-shadow: 0 6px 24px rgba(34,38,51,.06); min-height: 70vh;
  }
  .panel { display: none; }
  .panel.active { display: block; }
  .grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(290px, 1fr)); gap: 16px; }
  .card {
    border: 1px solid var(--border); border-radius: var(--radius); padding: 16px;
    background: #FFFDFB; display: flex; flex-direction: column; gap: 10px;
  }
  .row { display: flex; align-items: center; gap: 10px; flex-wrap: wrap; }
  .between { justify-content: space-between; }
  .btn {
    border: 0; border-radius: 10px; padding: 9px 14px; font-weight: 700; font-size: 13px;
    cursor: pointer; background: var(--accent); color: #fff; transition: transform .08s, opacity .15s;
  }
  .btn:hover { opacity: .92; }
  .btn:active { transform: scale(.97); }
  .btn.sec { background: #EFE8DE; color: var(--ink); }
  .btn.cyan { background: var(--cyan); color: #fff; }
  .btn.green { background: var(--green); color: #fff; }
  .btn.danger { background: #E53935; color: #fff; }
  .btn.sm { padding: 6px 10px; font-size: 12px; border-radius: 8px; }
  input[type=text], select {
    border: 1.5px solid var(--border); border-radius: 10px; padding: 9px 12px;
    font-size: 14px; background: #fff; color: var(--ink); width: 100%;
  }
  label { font-size: 12px; font-weight: 700; color: var(--muted); display: block; margin-bottom: 4px; }
  .swatch {
    width: 44px; height: 44px; border-radius: 12px; display: grid; place-items: center;
    color: #fff; font-size: 20px; font-weight: 800; flex-shrink: 0; overflow: hidden;
  }
  .swatch img { width: 100%; height: 100%; object-fit: cover; }
  .dropzone {
    border: 2px dashed #D6C9B8; border-radius: 14px; padding: 20px; text-align: center;
    background: #FAF6F0; cursor: pointer; transition: border-color .15s, background .15s;
  }
  .dropzone.drag { border-color: var(--accent); background: #FFF1EB; }
  .track-list { list-style: none; padding: 0; margin: 0; display: flex; flex-direction: column; gap: 6px; }
  .track-item {
    display: flex; align-items: center; justify-content: space-between; gap: 8px;
    padding: 8px 10px; border-radius: 10px; background: #FAF6F0; border: 1px solid var(--border);
  }
  .track-title { font-weight: 600; font-size: 14px; }
  .track-sub { font-size: 12px; color: var(--muted); }
  .progress-wrap { background: #ECE5DC; height: 10px; border-radius: 999px; overflow: hidden; cursor: pointer; }
  .progress-bar { background: var(--accent); height: 100%; width: 0%; transition: width .2s; }
  .nfc-box {
    border: 2px solid var(--cyan); background: #F0FAFE; border-radius: 16px; padding: 18px;
    margin-bottom: 18px;
  }
  .nfc-box.pairing { border-color: var(--accent); background: #FFF2EC; animation: pulse 1.4s infinite; }
  @keyframes pulse { 0%,100% { box-shadow: 0 0 0 0 rgba(255,107,66,.28); } 50% { box-shadow: 0 0 0 10px rgba(255,107,66,0); } }
  .uid-code {
    font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-weight: 800;
    background: #222633; color: #FFD54F; padding: 4px 10px; border-radius: 8px; font-size: 13px;
  }
  .toast {
    position: fixed; bottom: 20px; right: 20px; background: #222633; color: #fff;
    padding: 12px 18px; border-radius: 12px; font-weight: 600; font-size: 14px;
    box-shadow: 0 8px 24px rgba(0,0,0,.22); opacity: 0; pointer-events: none; transition: opacity .2s;
    z-index: 99;
  }
  .toast.show { opacity: 1; }
  .np-banner {
    background: #222633; color: #fff; border-radius: 16px; padding: 18px; margin-bottom: 16px;
  }
  .color-dots { display: flex; gap: 6px; flex-wrap: wrap; }
  .color-dot {
    width: 26px; height: 26px; border-radius: 50%; border: 2px solid transparent; cursor: pointer;
  }
  .color-dot.sel { border-color: #222633; transform: scale(1.12); }
</style>
</head>
<body>
<header>
  <div class="brand">
    <div class="brand-badge">♪</div>
    <div>
      <h1>YotoSwitch Manager</h1>
      <small id="hdr-sub">Connected to Nintendo Switch</small>
    </div>
  </div>
  <div class="row">
    <span class="pill" id="hdr-bat" style="display:none;">🔋 --%</span>
    <span class="pill" id="hdr-nfc">NFC: Checking...</span>
    <span class="pill" id="hdr-play">Idle</span>
  </div>
</header>

<div class="tabs">
  <button class="tab active" onclick="showTab('playlists', this)">Playlists &amp; MP3s</button>
  <button class="tab" onclick="showTab('cards', this)">NFC Cards (NTAG215)</button>
  <button class="tab" onclick="showTab('player', this)">Remote Player</button>
  <button class="tab" onclick="showTab('clock', this)">Alarm &amp; Weather</button>
  <button class="tab" onclick="showTab('sync', this)">Sync Switches</button>
</div>

<main>
  <!-- TAB 1: PLAYLISTS -->
  <section id="tab-playlists" class="panel active">
    <div class="card" style="margin-bottom:18px; background:#FAF6F0;">
      <div class="row between">
        <strong>Create New Playlist</strong>
        <button class="btn sec sm" onclick="rescan()">Rescan SD Card</button>
      </div>
      <div class="row" style="align-items:flex-end;">
        <div style="flex:2; min-width:180px;">
          <label>Playlist Name</label>
          <input type="text" id="new-pl-name" placeholder="e.g. Bedtime Stories">
        </div>
        <div style="flex:1; min-width:130px;">
          <label>Icon</label>
          <select id="new-pl-icon">
            <option value="music">Music Note</option>
            <option value="star">Star</option>
            <option value="rocket">Rocket</option>
            <option value="dino">Dino</option>
            <option value="book">Story Book</option>
            <option value="moon">Bedtime Moon</option>
            <option value="train">Train</option>
            <option value="heart">Heart</option>
            <option value="sun">Sunshine</option>
            <option value="robot">Robot</option>
            <option value="cat">Cat</option>
            <option value="castle">Castle</option>
          </select>
        </div>
        <div>
          <label>Color</label>
          <div class="color-dots" id="new-pl-colors"></div>
        </div>
        <button class="btn" onclick="createPlaylist()">+ Create</button>
      </div>
    </div>

    <div id="playlist-grid" class="grid"></div>

    <div id="playlist-editor" class="card" style="display:none; margin-top:20px; border-color:var(--accent);">
      <div class="row between">
        <div class="row">
          <div id="ed-swatch" class="swatch"></div>
          <div>
            <h3 id="ed-title" style="margin:0;"></h3>
            <small id="ed-id" style="color:var(--muted);"></small>
          </div>
        </div>
        <div class="row">
          <button class="btn green sm" onclick="playCurrentEditorPlaylist()">▶ Play on Switch</button>
          <button class="btn cyan sm" onclick="startPairForEditor()">📡 Program NFC Card</button>
          <button class="btn danger sm" onclick="deleteCurrentEditorPlaylist()">Delete Playlist</button>
        </div>
      </div>

      <div class="row" style="align-items:flex-end; background:#FAF6F0; padding:12px; border-radius:12px; border:1px solid var(--border);">
        <div style="flex:2; min-width:170px;">
          <label>Rename Playlist</label>
          <input type="text" id="ed-name" placeholder="Playlist name">
        </div>
        <div style="flex:1; min-width:130px;">
          <label>Icon</label>
          <select id="ed-icon">
            <option value="music">Music Note</option>
            <option value="star">Star</option>
            <option value="rocket">Rocket</option>
            <option value="dino">Dino</option>
            <option value="book">Story Book</option>
            <option value="moon">Bedtime Moon</option>
            <option value="train">Train</option>
            <option value="heart">Heart</option>
            <option value="sun">Sunshine</option>
            <option value="robot">Robot</option>
            <option value="cat">Cat</option>
            <option value="castle">Castle</option>
          </select>
        </div>
        <div>
          <label>Color</label>
          <div class="color-dots" id="ed-colors"></div>
        </div>
        <button class="btn" onclick="savePlaylistEdits()">Save Changes</button>
      </div>

      <div class="row" style="margin-top:6px;">
        <div style="flex:1; min-width:240px;">
          <div class="dropzone" id="mp3-dropzone" onclick="document.getElementById('mp3-input').click()">
            <strong>Drop MP3 files here</strong> or click to browse<br>
            <small style="color:var(--muted);">Streams directly to Switch SD card (supports multiple files)</small>
            <input type="file" id="mp3-input" accept=".mp3,audio/mpeg" multiple style="display:none">
          </div>
          <div id="upload-status" style="margin-top:8px; display:none;">
            <div class="row between"><small id="upload-label">Uploading...</small><small id="upload-pct">0%</small></div>
            <div class="progress-wrap"><div class="progress-bar" id="upload-bar"></div></div>
          </div>
        </div>
        <div style="width:210px;">
          <label>Optional Cover Art (JPG/PNG)</label>
          <input type="file" id="cover-input" accept="image/jpeg,image/png" onchange="uploadCover(this.files[0])">
        </div>
      </div>

      <h4 style="margin:10px 0 4px;">Tracks (<span id="ed-count">0</span>)</h4>
      <ul id="ed-tracks" class="track-list"></ul>
    </div>
  </section>

  <!-- TAB 2: NFC CARDS -->
  <section id="tab-cards" class="panel">
    <div id="nfc-live-box" class="nfc-box">
      <div class="row between">
        <div>
          <strong style="font-size:16px;">📡 Live Switch NFC Reader</strong>
          <div id="nfc-status-msg" style="font-size:13px; color:var(--muted); margin-top:2px;">Checking reader...</div>
        </div>
        <div class="row">
          <span style="font-size:12px; color:var(--muted);">Last Scanned UID:</span>
          <span class="uid-code" id="nfc-last-uid">None</span>
        </div>
      </div>
      <hr style="border:0; border-top:1px solid rgba(0,0,0,.08); margin:14px 0;">
      <div class="row" style="align-items:flex-end;">
        <div style="flex:2; min-width:180px;">
          <label>Playlist to Assign</label>
          <select id="pair-playlist"></select>
        </div>
        <div style="flex:1; min-width:150px;">
          <label>Card Label (optional)</label>
          <input type="text" id="pair-label" placeholder="e.g. Blue Rocket Card">
        </div>
        <button class="btn" id="btn-pair-toggle" onclick="togglePairingMode()">Tap Card to Program</button>
        <button class="btn sec" onclick="bindLastUid()">Use Last UID</button>
      </div>
      <div id="pair-hint" style="display:none; margin-top:10px; font-weight:700; color:var(--accent-dark);">
        Waiting for card... Hold any NTAG215 card against your Right Joy-Con thumbstick (or Pro Controller center)!
      </div>
    </div>

    <div class="card" style="margin-bottom:18px;">
      <strong>Manual Card Entry</strong>
      <div class="row" style="align-items:flex-end;">
        <div style="flex:1; min-width:180px;">
          <label>NTAG215 UID (Hex)</label>
          <input type="text" id="manual-uid" placeholder="04:A1:B2:C3:D4:E5:F6">
        </div>
        <div style="flex:1; min-width:160px;">
          <label>Playlist</label>
          <select id="manual-playlist"></select>
        </div>
        <div style="flex:1; min-width:140px;">
          <label>Label</label>
          <input type="text" id="manual-label" placeholder="My Card">
        </div>
        <button class="btn cyan" onclick="bindManualCard()">Save Card</button>
      </div>
    </div>

    <h3 style="margin:6px 0 10px;">Programmed Cards (<span id="card-count">0</span>)</h3>
    <div id="cards-list" class="grid"></div>
  </section>

  <!-- TAB 3: REMOTE PLAYER -->
  <section id="tab-player" class="panel">
    <div class="np-banner">
      <div class="row between">
        <div>
          <small id="rp-playlist" style="color:#FFB74D; font-weight:700;">NO PLAYLIST</small>
          <h2 id="rp-track" style="margin:4px 0 2px;">Nothing Playing</h2>
          <small id="rp-artist" style="color:#B0BEC5;"></small>
        </div>
        <span class="pill" id="rp-state">Stopped</span>
      </div>
      <div style="margin:16px 0 6px;">
        <div class="progress-wrap" id="rp-seek-wrap" onclick="seekClick(event)">
          <div class="progress-bar" id="rp-bar"></div>
        </div>
        <div class="row between" style="margin-top:6px; font-size:12px; color:#CFD8DC;">
          <span id="rp-pos">0:00</span>
          <span id="rp-dur">0:00</span>
        </div>
      </div>
      <div class="row" style="justify-content:center; margin-top:14px; gap:10px;">
        <button class="btn sec" onclick="ctrl({action:'prev'})">⏮ Prev</button>
        <button class="btn sec" onclick="ctrl({action:'seek_rel', value:-15})">⏪ -15s</button>
        <button class="btn" style="padding:12px 26px; font-size:16px;" id="rp-playbtn" onclick="ctrl({action:'toggle'})">▶ Play</button>
        <button class="btn sec" onclick="ctrl({action:'seek_rel', value:15})">⏩ +15s</button>
        <button class="btn sec" onclick="ctrl({action:'next'})">⏭ Next</button>
      </div>
      <div class="row between" style="margin-top:18px; padding-top:14px; border-top:1px solid rgba(255,255,255,.12);">
        <div class="row" style="flex:1; max-width:340px;">
          <span style="font-size:13px;">🔊 Volume</span>
          <input type="range" id="rp-vol" min="0" max="100" value="85" style="flex:1;" onchange="ctrl({action:'volume', value:this.value/100})">
          <span id="rp-vol-lbl" style="font-size:13px; width:36px;">85%</span>
        </div>
        <div class="row">
          <button class="btn sec sm" id="rp-repeat" onclick="cycleRepeat()">Repeat: Playlist</button>
          <button class="btn sec sm" id="rp-shuffle" onclick="toggleShuffle()">Shuffle: Off</button>
          <button class="btn sec sm" id="rp-dim" onclick="ctrl({action:'toggle_dim'})">🕒 Clock Mode</button>
        </div>
      </div>
    </div>

    <div class="card" style="margin-bottom:16px; border-color:var(--cyan);">
      <div class="row between">
        <div>
          <strong style="font-size:16px;">📺 Cast to Google Home / Nest Speakers</strong>
          <div id="cast-status-txt" style="font-size:13px; color:var(--muted); margin-top:2px;">Output: Switch Speakers</div>
        </div>
        <div class="row">
          <button class="btn cyan sm" id="btn-cast-scan" onclick="scanCast()">🔍 Scan Speakers</button>
          <button class="btn sec sm" id="btn-cast-disc" style="display:none;" onclick="disconnectCast()">Back to Switch</button>
        </div>
      </div>
      <div id="cast-devices-list" class="grid" style="margin-top:8px;"></div>
      <hr style="border:0; border-top:1px solid var(--border); margin:10px 0;">
      <div class="row" style="align-items:flex-end;">
        <div style="flex:1; min-width:140px;">
          <label>Save Speaker Name (Manual Fallback)</label>
          <input type="text" id="cast-add-name" placeholder="e.g. Living Room">
        </div>
        <div style="flex:1; min-width:140px;">
          <label>Speaker IP Address</label>
          <input type="text" id="cast-add-ip" placeholder="192.168.1.50">
        </div>
        <div style="width:92px;">
          <label>Port</label>
          <input type="text" id="cast-add-port" value="8009">
        </div>
        <button class="btn sec" onclick="saveCastSpeaker()">+ Save Speaker</button>
      </div>
      <details style="margin-top:10px;">
        <summary style="cursor:pointer; font-size:13px; font-weight:700; color:var(--muted);">🔍 Live Cast &amp; Audio Stream Debug Log</summary>
        <div class="row" style="margin:8px 0;">
          <button class="btn sec sm" onclick="loadCastLog()">Refresh Log</button>
          <button class="btn sec sm" onclick="clearCastLog()">Clear Log</button>
          <small style="color:var(--muted);">Also available at <code>/api/cast/log</code></small>
        </div>
        <pre id="cast-debug-log" style="background:#151822; color:#C5E1A5; padding:10px; border-radius:10px; font-size:11px; max-height:240px; overflow:auto; white-space:pre-wrap; margin:0;">Click Refresh Log while casting...</pre>
      </details>
    </div>
  </section>

  <!-- TAB 4: ALARM & WEATHER -->
  <section id="tab-clock" class="panel">
    <div class="card" style="border-color:var(--accent); margin-bottom:16px;">
      <div class="row between">
        <div>
          <strong style="font-size:16px;">⏰ Wake-Up Alarm Clock</strong>
          <div id="alm-summary" style="font-size:13px; color:var(--muted); margin-top:2px;">Loading alarm settings...</div>
        </div>
        <div class="row">
          <label style="display:flex; align-items:center; gap:6px; margin:0; font-size:14px; color:var(--text);">
            <input type="checkbox" id="alm-enabled" style="width:auto;" onchange="saveAlarm()"> Enabled
          </label>
          <button class="btn sec sm" onclick="testAlarm()">▶ Test Alarm</button>
        </div>
      </div>
      <div class="row" style="align-items:flex-end; margin-top:6px;">
        <div style="width:140px;">
          <label>Wake-Up Time</label>
          <input type="time" id="alm-time" value="07:00">
        </div>
        <div style="flex:1; min-width:180px;">
          <label>Wake-Up Playlist</label>
          <select id="alm-playlist"></select>
        </div>
        <div style="width:160px;">
          <label>Alarm Volume (<span id="alm-vol-lbl">75%</span>)</label>
          <input type="range" id="alm-vol" min="10" max="100" step="5" value="75" oninput="document.getElementById('alm-vol-lbl').textContent=this.value+'%'">
        </div>
      </div>
      <div class="row" style="margin-top:8px; align-items:center;">
        <label style="display:flex; align-items:center; gap:6px; margin:0 12px 0 0; font-size:13px; color:var(--text);">
          <input type="checkbox" id="alm-repeat" style="width:auto;" onchange="toggleAlarmRepeatUI()"> Repeat on days:
        </label>
        <div id="alm-days-wrap" class="row" style="gap:6px;">
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="0" style="width:auto;"> Sun</label>
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="1" style="width:auto;"> Mon</label>
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="2" style="width:auto;"> Tue</label>
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="3" style="width:auto;"> Wed</label>
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="4" style="width:auto;"> Thu</label>
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="5" style="width:auto;"> Fri</label>
          <label style="margin:0;"><input type="checkbox" class="alm-day" data-bit="6" style="width:auto;"> Sat</label>
        </div>
      </div>
      <div class="row" style="margin-top:10px;">
        <button class="btn" onclick="saveAlarm()">Save Alarm</button>
        <button class="btn sec sm" onclick="setAlarmDaysPreset(0x3E)">Weekdays</button>
        <button class="btn sec sm" onclick="setAlarmDaysPreset(0x41)">Weekends</button>
        <button class="btn sec sm" onclick="setAlarmDaysPreset(0x7F)">Every Day</button>
      </div>
    </div>

    <div class="card" style="border-color:var(--cyan);">
      <div class="row between">
        <div>
          <strong style="font-size:16px;">🌤 Standby Clock Weather (Open-Meteo)</strong>
          <div id="wx-summary" style="font-size:13px; color:var(--muted); margin-top:2px;">Enter a zip code or city name (no API key needed)</div>
        </div>
        <button class="btn cyan sm" onclick="refreshWeather()">↻ Refresh</button>
      </div>
      <div class="row" style="align-items:flex-end; margin-top:6px;">
        <div style="flex:1; min-width:180px;">
          <label>Zip Code or City Name</label>
          <input type="text" id="wx-zip" placeholder="e.g. 90210 or Seattle">
        </div>
        <div style="width:170px;">
          <label>Temperature Units</label>
          <select id="wx-unit">
            <option value="F">Fahrenheit (°F)</option>
            <option value="C">Celsius (°C)</option>
          </select>
        </div>
        <button class="btn" onclick="saveWeather()">Save Weather</button>
      </div>
    </div>
  </section>

  <!-- TAB 5: SWITCH-TO-SWITCH SYNC -->
  <section id="tab-sync" class="panel">
    <div class="card" style="border-color:var(--green); margin-bottom:16px;">
      <div class="row between">
        <div>
          <strong style="font-size:16px;">🔄 Sync Playlists, MP3s &amp; NFC Cards From Another Switch</strong>
          <div style="font-size:13px; color:var(--muted); margin-top:2px;">
            Open YotoSwitch on both Switches on the same Wi-Fi. Shared NTAG215 cards will automatically work on both!
          </div>
        </div>
        <button class="btn cyan sm" id="btn-sync-scan" onclick="scanSyncPeers()">🔍 Find Switches</button>
      </div>
      <div id="sync-peers-list" class="grid" style="margin-top:10px;"></div>
      <hr style="border:0; border-top:1px solid var(--border); margin:12px 0;">
      <div class="row" style="align-items:flex-end;">
        <div style="flex:1; min-width:170px;">
          <label>Source Switch IP Address</label>
          <input type="text" id="sync-ip" placeholder="e.g. 192.168.1.42">
        </div>
        <div style="width:92px;">
          <label>Port</label>
          <input type="text" id="sync-port" value="8080">
        </div>
        <div style="flex:1; min-width:210px;">
          <label>Sync Mode</label>
          <select id="sync-mode">
            <option value="merge">Smart Merge (Keep this Switch's extra playlists)</option>
            <option value="mirror">Exact Mirror (Match source Switch exactly)</option>
          </select>
        </div>
        <button class="btn green" id="btn-sync-start" onclick="startSyncFromInput()">Start Sync</button>
        <button class="btn danger" id="btn-sync-cancel" style="display:none;" onclick="cancelSync()">Cancel</button>
      </div>
      <div id="sync-progress-box" style="margin-top:12px; display:none;">
        <div class="row between">
          <strong id="sync-status-msg" style="font-size:13px;">Ready</strong>
          <small id="sync-pct">0%</small>
        </div>
        <div class="progress-wrap" style="margin-top:6px;"><div class="progress-bar" id="sync-bar" style="background:var(--green);"></div></div>
        <small id="sync-detail" style="color:var(--muted); display:block; margin-top:6px;"></small>
      </div>
    </div>
  </section>
</main>

<div id="toast" class="toast"></div>

<script>
const COLORS = ['#FF7043','#29B6F6','#66BB6A','#AB47BC','#FFA726','#EC407A','#26A69A','#5C6BC0'];
const ICONS = {
  music:'♪', star:'★', rocket:'🚀', dino:'🦖', book:'📖', moon:'🌙',
  train:'🚂', heart:'♥', sun:'☀', robot:'🤖', cat:'🐱', castle:'🏰'
};
let selectedColor = COLORS[0];
let editColor = COLORS[0];
let playlists = [];
let cards = [];
let statusData = {};
let editingId = null;

function toast(msg) {
  const t = document.getElementById('toast');
  t.textContent = msg;
  t.classList.add('show');
  clearTimeout(window._tt);
  window._tt = setTimeout(() => t.classList.remove('show'), 2800);
}

function fmtTime(sec) {
  sec = Math.max(0, Math.floor(sec || 0));
  const m = Math.floor(sec / 60), s = sec % 60;
  return m + ':' + (s < 10 ? '0' : '') + s;
}

function showTab(name, btn) {
  document.querySelectorAll('.panel').forEach(p => p.classList.remove('active'));
  document.querySelectorAll('.tab').forEach(b => b.classList.remove('active'));
  document.getElementById('tab-' + name).classList.add('active');
  if (btn) btn.classList.add('active');
  if (name === 'player') loadCastDevices();
  if (name === 'clock') loadClockSettings();
  if (name === 'sync') pollSyncStatus();
}

function initColorPicker() {
  const wrap = document.getElementById('new-pl-colors');
  wrap.innerHTML = '';
  COLORS.forEach(c => {
    const d = document.createElement('div');
    d.className = 'color-dot' + (c === selectedColor ? ' sel' : '');
    d.style.background = c;
    d.onclick = () => { selectedColor = c; initColorPicker(); };
    wrap.appendChild(d);
  });
}

function renderEditColors() {
  const wrap = document.getElementById('ed-colors');
  wrap.innerHTML = '';
  COLORS.forEach(c => {
    const d = document.createElement('div');
    d.className = 'color-dot' + (c === editColor ? ' sel' : '');
    d.style.background = c;
    d.onclick = () => { editColor = c; renderEditColors(); };
    wrap.appendChild(d);
  });
}

async function api(path, opts = {}) {
  const res = await fetch(path, opts);
  const txt = await res.text();
  try { return JSON.parse(txt); } catch { return { ok: res.ok, text: txt }; }
}

async function loadAll() {
  const [plRes, cardRes] = await Promise.all([api('/api/playlists'), api('/api/cards')]);
  playlists = plRes.playlists || [];
  cards = cardRes.cards || [];
  renderPlaylists();
  renderCards();
  populateSelects();
  if (editingId) openEditor(editingId, true);
}

function populateSelects() {
  ['pair-playlist', 'manual-playlist'].forEach(id => {
    const sel = document.getElementById(id);
    const prev = sel.value;
    sel.innerHTML = playlists.map(p => `<option value="${p.id}">${esc(p.name)} (${p.tracks.length} tracks)</option>`).join('');
    if (prev && playlists.some(p => p.id === prev)) sel.value = prev;
  });
  const almSel = document.getElementById('alm-playlist');
  if (almSel) {
    const prev = almSel.value;
    almSel.innerHTML = '<option value="">(Current / First Playlist)</option>' +
      playlists.map(p => `<option value="${p.id}">${esc(p.name)} (${p.tracks.length} tracks)</option>`).join('');
    if (prev) almSel.value = prev;
  }
}

function esc(s) {
  return String(s || '').replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
}

function renderPlaylists() {
  const grid = document.getElementById('playlist-grid');
  if (!playlists.length) {
    grid.innerHTML = '<div class="card">No playlists yet. Create one above!</div>';
    return;
  }
  grid.innerHTML = playlists.map(p => {
    const linked = cards.filter(c => c.playlist_id === p.id).length;
    const coverHtml = p.cover_file
      ? `<img src="/api/playlists/${encodeURIComponent(p.id)}/cover?t=${Date.now()}" alt="">`
      : (ICONS[p.icon] || '♪');
    return `
      <div class="card" style="border-left:5px solid ${esc(p.color)};">
        <div class="row between">
          <div class="row" style="flex:1; min-width:0;">
            <div class="swatch" style="background:${esc(p.color)};">${coverHtml}</div>
            <div style="min-width:0;">
              <div style="font-weight:800; font-size:15px; white-space:nowrap; overflow:hidden; text-overflow:ellipsis;">${esc(p.name)}</div>
              <small style="color:var(--muted);">${p.tracks.length} MP3s · ${linked} NFC card${linked===1?'':'s'}</small>
            </div>
          </div>
        </div>
        <div class="row">
          <button class="btn sm" data-id="${esc(p.id)}" onclick="openEditor(this.dataset.id)">Manage MP3s</button>
          <button class="btn green sm" data-id="${esc(p.id)}" onclick="ctrl({action:'play_playlist', playlist_id:this.dataset.id})">▶ Play</button>
          <button class="btn cyan sm" data-id="${esc(p.id)}" onclick="quickPair(this.dataset.id)">📡 Pair Card</button>
        </div>
      </div>`;
  }).join('');
}

function openEditor(id, silent) {
  const pl = playlists.find(p => p.id === id);
  const ed = document.getElementById('playlist-editor');
  if (!pl) { ed.style.display = 'none'; editingId = null; return; }
  editingId = id;
  ed.style.display = 'flex';
  document.getElementById('ed-title').textContent = pl.name;
  document.getElementById('ed-id').textContent = 'Folder: /switch/YotoSwitch/playlists/' + pl.id;
  document.getElementById('ed-count').textContent = pl.tracks.length;
  const nameInput = document.getElementById('ed-name');
  if (!silent || document.activeElement !== nameInput) {
    nameInput.value = pl.name;
    document.getElementById('ed-icon').value = pl.icon || 'music';
    editColor = pl.color || COLORS[0];
    renderEditColors();
  }
  const sw = document.getElementById('ed-swatch');
  sw.style.background = pl.color;
  sw.innerHTML = pl.cover_file ? `<img src="/api/playlists/${encodeURIComponent(pl.id)}/cover?t=${Date.now()}">` : (ICONS[pl.icon] || '♪');

  const ul = document.getElementById('ed-tracks');
  if (!pl.tracks.length) {
    ul.innerHTML = '<li class="track-item"><span class="track-sub">No MP3 files yet — drop MP3s above to upload!</span></li>';
  } else {
    ul.innerHTML = pl.tracks.map((t, idx) => `
      <li class="track-item">
        <div style="min-width:0; flex:1;">
          <div class="track-title">${idx + 1}. ${esc(t.title)}</div>
          <div class="track-sub">${esc(t.filename)}${t.artist ? ' · ' + esc(t.artist) : ''}${t.duration_sec > 0 ? ' · ' + fmtTime(t.duration_sec) : ''}</div>
        </div>
        <div class="row">
          <button class="btn sec sm" onclick="moveTrack(${idx}, -1)" ${idx===0?'disabled':''}>↑</button>
          <button class="btn sec sm" onclick="moveTrack(${idx}, 1)" ${idx===pl.tracks.length-1?'disabled':''}>↓</button>
          <button class="btn danger sm" data-fn="${esc(t.filename)}" onclick="deleteTrack(this.dataset.fn)">✕</button>
        </div>
      </li>`).join('');
  }
  if (!silent) ed.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
}

async function createPlaylist() {
  const name = document.getElementById('new-pl-name').value.trim();
  if (!name) return toast('Enter a playlist name first');
  const icon = document.getElementById('new-pl-icon').value;
  const res = await api('/api/playlists', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ name, color: selectedColor, icon })
  });
  if (res.ok) {
    document.getElementById('new-pl-name').value = '';
    toast('Created playlist: ' + name);
    await loadAll();
    if (res.id) openEditor(res.id);
  } else {
    toast('Failed to create playlist');
  }
}

async function savePlaylistEdits() {
  if (!editingId) return;
  const name = document.getElementById('ed-name').value.trim();
  if (!name) return toast('Playlist name cannot be empty');
  const icon = document.getElementById('ed-icon').value;
  const res = await api('/api/playlists/' + encodeURIComponent(editingId), {
    method: 'PUT', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ name, color: editColor, icon })
  });
  if (res.ok) {
    toast('Saved playlist: ' + name);
    await loadAll();
  } else {
    toast('Failed to save playlist');
  }
}

async function deleteCurrentEditorPlaylist() {
  if (!editingId) return;
  if (!confirm('Delete this playlist and all its MP3 files from the Switch?')) return;
  const res = await api('/api/playlists/' + encodeURIComponent(editingId), { method: 'DELETE' });
  if (res.ok) {
    editingId = null;
    document.getElementById('playlist-editor').style.display = 'none';
    toast('Playlist deleted');
    loadAll();
  }
}

function playCurrentEditorPlaylist() {
  if (editingId) ctrl({ action: 'play_playlist', playlist_id: editingId });
}

function quickPair(playlistId) {
  document.querySelectorAll('.tab')[1].click();
  document.getElementById('pair-playlist').value = playlistId;
  startPairing(playlistId);
}

function startPairForEditor() {
  if (editingId) quickPair(editingId);
}

async function uploadFiles(fileList) {
  if (!editingId || !fileList || !fileList.length) return;
  const wrap = document.getElementById('upload-status');
  const lbl = document.getElementById('upload-label');
  const pct = document.getElementById('upload-pct');
  const bar = document.getElementById('upload-bar');
  wrap.style.display = 'block';

  for (let i = 0; i < fileList.length; i++) {
    const file = fileList[i];
    lbl.textContent = `Uploading (${i+1}/${fileList.length}): ${file.name}`;
    await new Promise((resolve, reject) => {
      const xhr = new XMLHttpRequest();
      xhr.open('POST', `/api/playlists/${encodeURIComponent(editingId)}/upload?filename=${encodeURIComponent(file.name)}`);
      xhr.upload.onprogress = e => {
        if (e.lengthComputable) {
          const p = Math.round((e.loaded / e.total) * 100);
          pct.textContent = p + '%';
          bar.style.width = p + '%';
        }
      };
      xhr.onload = () => resolve();
      xhr.onerror = () => reject();
      xhr.send(file);
    }).catch(() => toast('Upload failed: ' + file.name));
  }
  wrap.style.display = 'none';
  bar.style.width = '0%';
  toast(`Uploaded ${fileList.length} file(s)!`);
  loadAll();
}

async function uploadCover(file) {
  if (!editingId || !file) return;
  const ext = file.name.toLowerCase().endsWith('.png') ? 'png' : 'jpg';
  const res = await fetch(`/api/playlists/${encodeURIComponent(editingId)}/cover?ext=${ext}`, {
    method: 'POST', body: file
  });
  if (res.ok) { toast('Cover art updated!'); loadAll(); }
  else toast('Cover upload failed');
}

async function deleteTrack(filename) {
  if (!editingId) return;
  const res = await api(`/api/playlists/${encodeURIComponent(editingId)}/tracks/${encodeURIComponent(filename)}`, { method: 'DELETE' });
  if (res.ok) { toast('Track deleted'); loadAll(); }
}

async function moveTrack(idx, delta) {
  const pl = playlists.find(p => p.id === editingId);
  if (!pl) return;
  const names = pl.tracks.map(t => t.filename);
  const target = idx + delta;
  if (target < 0 || target >= names.length) return;
  [names[idx], names[target]] = [names[target], names[idx]];
  await api(`/api/playlists/${encodeURIComponent(editingId)}/reorder`, {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ tracks: names })
  });
  loadAll();
}

function renderCards() {
  document.getElementById('card-count').textContent = cards.length;
  const list = document.getElementById('cards-list');
  if (!cards.length) {
    list.innerHTML = '<div class="card">No NFC cards programmed yet. Tap a card above to link it!</div>';
    return;
  }
  list.innerHTML = cards.map(c => {
    const pl = playlists.find(p => p.id === c.playlist_id);
    const plName = pl ? pl.name : c.playlist_id;
    const plColor = pl ? pl.color : '#607D8B';
    return `
      <div class="card" style="border-top:4px solid ${esc(plColor)};">
        <div class="row between">
          <strong>${esc(c.label || 'NTAG215 Card')}</strong>
          <span class="uid-code">${esc(c.uid)}</span>
        </div>
        <div style="font-size:13px; color:var(--muted);">Triggers: <strong style="color:var(--ink);">${esc(plName)}</strong></div>
        <div class="row">
          <button class="btn green sm" data-uid="${esc(c.uid)}" onclick="simulateTap(this.dataset.uid)">▶ Test Tap</button>
          <button class="btn danger sm" data-uid="${esc(c.uid)}" onclick="deleteCard(this.dataset.uid)">Unlink</button>
        </div>
      </div>`;
  }).join('');
}

async function startPairing(plId) {
  const label = document.getElementById('pair-label').value.trim();
  await api('/api/nfc/pair', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ active: true, playlist_id: plId, label })
  });
  toast('Tap an NTAG215 card on your Switch Right Stick!');
  pollStatus();
}

async function togglePairingMode() {
  if (statusData.pairing_active) {
    await api('/api/nfc/pair', {
      method: 'POST', headers: {'Content-Type':'application/json'},
      body: JSON.stringify({ active: false })
    });
    toast('Pairing cancelled');
    pollStatus();
  } else {
    const plId = document.getElementById('pair-playlist').value;
    if (!plId) return toast('Create a playlist first');
    await startPairing(plId);
  }
}

async function bindLastUid() {
  const uid = statusData.nfc && statusData.nfc.last_uid;
  const plId = document.getElementById('pair-playlist').value;
  const label = document.getElementById('pair-label').value.trim();
  if (!uid) return toast('No NFC card has been tapped yet');
  if (!plId) return toast('Select a playlist first');
  const res = await api('/api/cards', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ uid, playlist_id: plId, label })
  });
  if (res.ok) { toast('Card programmed!'); loadAll(); }
}

async function bindManualCard() {
  const uid = document.getElementById('manual-uid').value.trim();
  const plId = document.getElementById('manual-playlist').value;
  const label = document.getElementById('manual-label').value.trim();
  if (!uid || !plId) return toast('Enter a UID and pick a playlist');
  const res = await api('/api/cards', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ uid, playlist_id: plId, label })
  });
  if (res.ok) {
    document.getElementById('manual-uid').value = '';
    document.getElementById('manual-label').value = '';
    toast('Card saved!');
    loadAll();
  } else toast('Invalid UID or playlist');
}

async function deleteCard(uid) {
  const res = await api('/api/cards/' + encodeURIComponent(uid), { method: 'DELETE' });
  if (res.ok) { toast('Card unlinked'); loadAll(); }
}

async function simulateTap(uid) {
  await api('/api/nfc/simulate', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ uid })
  });
  toast('Simulated tap: ' + uid);
}

async function ctrl(payload) {
  await api('/api/player/control', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify(payload)
  });
  pollStatus();
}

async function rescan() {
  await ctrl({ action: 'rescan' });
  toast('Rescanned SD card');
  loadAll();
}

function seekClick(e) {
  const dur = statusData.duration_sec || 0;
  if (dur <= 0) return;
  const rect = e.currentTarget.getBoundingClientRect();
  const frac = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
  ctrl({ action: 'seek', value: frac * dur });
}

function cycleRepeat() {
  const next = ((statusData.repeat_mode || 0) + 1) % 3;
  ctrl({ action: 'repeat', value: next });
}

function toggleShuffle() {
  ctrl({ action: 'shuffle', value: !statusData.shuffle });
}

async function loadCastDevices() {
  try {
    const res = await api('/api/cast/devices');
    if (!res || !res.ok) return;
    const list = document.getElementById('cast-devices-list');
    const stTxt = document.getElementById('cast-status-txt');
    const discBtn = document.getElementById('btn-cast-disc');
    const scanBtn = document.getElementById('btn-cast-scan');
    scanBtn.textContent = res.scanning ? 'Scanning...' : '🔍 Scan Speakers';
    stTxt.textContent = res.connected
      ? ('Casting to: ' + res.active_name + ' (' + res.active_ip + ')')
      : (res.connecting ? ('Connecting to ' + res.active_name + '...') : 'Output: Switch Speakers');
    discBtn.style.display = (res.connected || res.connecting) ? 'inline-block' : 'none';

    const devs = res.devices || [];
    if (!devs.length) {
      list.innerHTML = '<div style="font-size:13px; color:var(--muted);">No Google Home speakers found yet. Click <b>Scan Speakers</b> or add one by IP below.</div>';
      return;
    }
    list.innerHTML = devs.map(d => {
      const isActive = (res.connected || res.connecting) && res.active_ip === d.ip;
      return `
        <div class="card" style="padding:12px; border-color:${isActive ? 'var(--cyan)' : 'var(--border)'}; background:${isActive ? '#EBF8FD' : '#FFFDFB'};">
          <div class="row between">
            <div>
              <strong>${d.is_group ? '🔊 ' : '🔈 '}${esc(d.name)}</strong>
              <div style="font-size:12px; color:var(--muted);">${esc(d.model || 'Google Cast')} · ${esc(d.ip)}:${d.port}</div>
            </div>
          </div>
          <div class="row">
            ${isActive
              ? '<button class="btn danger sm" onclick="disconnectCast()">Disconnect</button>'
              : `<button class="btn cyan sm" data-ip="${esc(d.ip)}" data-port="${d.port}" data-name="${esc(d.name)}" onclick="connectCast(this.dataset.ip, Number(this.dataset.port), this.dataset.name)">Cast Here</button>`}
            ${d.saved ? `<button class="btn sec sm" data-ip="${esc(d.ip)}" onclick="deleteSavedCast(this.dataset.ip)">Remove</button>` : ''}
          </div>
        </div>`;
    }).join('');
  } catch (e) {}
}

async function scanCast() {
  await api('/api/cast/scan', { method: 'POST' });
  toast('Scanning Wi-Fi for Google Home speakers...');
  loadCastDevices();
  setTimeout(loadCastDevices, 2100);
}

async function connectCast(ip, port, name) {
  await api('/api/cast/connect', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ ip, port, name })
  });
  toast('Connecting to ' + name + '...');
  setTimeout(() => { pollStatus(); loadCastDevices(); }, 900);
}

async function disconnectCast() {
  await api('/api/cast/connect', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ disconnect: true })
  });
  toast('Switched back to Switch speakers');
  setTimeout(() => { pollStatus(); loadCastDevices(); }, 400);
}

async function saveCastSpeaker() {
  const name = document.getElementById('cast-add-name').value.trim();
  const ip = document.getElementById('cast-add-ip').value.trim();
  const port = parseInt(document.getElementById('cast-add-port').value, 10) || 8009;
  if (!ip) return toast('Enter speaker IP address');
  const res = await api('/api/cast/save', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ name: name || ip, ip, port })
  });
  if (res.ok) {
    document.getElementById('cast-add-name').value = '';
    document.getElementById('cast-add-ip').value = '';
    toast('Saved speaker!');
    loadCastDevices();
  }
}

async function deleteSavedCast(ip) {
  await api('/api/cast/saved/' + encodeURIComponent(ip), { method: 'DELETE' });
  toast('Removed saved speaker');
  loadCastDevices();
}

async function loadCastLog() {
  try {
    const res = await fetch('/api/cast/log');
    const txt = await res.text();
    const el = document.getElementById('cast-debug-log');
    el.textContent = txt.trim() || '(no Cast events logged yet)';
    el.scrollTop = el.scrollHeight;
  } catch (e) {}
}

async function clearCastLog() {
  await fetch('/api/cast/log', { method: 'DELETE' });
  loadCastLog();
}

let wasSyncing = false;
async function pollSyncStatus() {
  try {
    const s = await api('/api/sync/status');
    if (!s || !s.ok) return;
    document.getElementById('btn-sync-scan').textContent = s.scanning ? 'Scanning...' : '🔍 Find Switches';
    const ipIn = document.getElementById('sync-ip');
    if (!ipIn.value && s.last_sync_ip) ipIn.value = s.last_sync_ip;

    const list = document.getElementById('sync-peers-list');
    const peers = s.peers || [];
    if (!peers.length) {
      list.innerHTML = '<div style="font-size:13px; color:var(--muted);">No other Switches found yet. Open YotoSwitch on both Switches and click <b>Find Switches</b>, or type its IP below.</div>';
    } else {
      list.innerHTML = peers.map(p => `
        <div class="card" style="padding:12px;">
          <div class="row between">
            <div>
              <strong>🎮 Switch @ ${esc(p.ip)}</strong>
              <div style="font-size:12px; color:var(--muted);">${p.saved && !p.playlist_count ? 'Last synced Switch' : (p.playlist_count + ' playlists · ' + p.card_count + ' NFC cards')}</div>
            </div>
            <button class="btn green sm" data-ip="${esc(p.ip)}" data-port="${p.port}" onclick="startSyncFrom(this.dataset.ip, Number(this.dataset.port))">Sync From Here</button>
          </div>
        </div>`).join('');
    }

    const box = document.getElementById('sync-progress-box');
    const startBtn = document.getElementById('btn-sync-start');
    const cancelBtn = document.getElementById('btn-sync-cancel');
    if (s.syncing || s.succeeded || s.failed) {
      box.style.display = 'block';
      document.getElementById('sync-status-msg').textContent = s.status_message || '';
      const pct = s.total_items > 0 ? Math.min(100, Math.round((s.completed_items / s.total_items) * 100)) : 0;
      document.getElementById('sync-pct').textContent = pct + '%';
      document.getElementById('sync-bar').style.width = pct + '%';
      document.getElementById('sync-detail').textContent = s.current_item
        ? ('Current: ' + s.current_item + ' · Downloaded: ' + s.tracks_downloaded + ' · Skipped: ' + s.tracks_skipped)
        : ('Playlists: ' + s.playlists_synced + ' · New MP3s: ' + s.tracks_downloaded + ' · Skipped: ' + s.tracks_skipped + ' · Cards: ' + s.cards_synced);
    }
    startBtn.disabled = !!s.syncing;
    cancelBtn.style.display = s.syncing ? 'inline-block' : 'none';

    if (wasSyncing && !s.syncing && s.succeeded) {
      toast('Switch sync complete!');
      loadAll();
    }
    wasSyncing = !!s.syncing;
  } catch (e) {}
}

async function scanSyncPeers() {
  await api('/api/sync/scan', { method: 'POST' });
  toast('Scanning Wi-Fi for other YotoSwitches...');
  pollSyncStatus();
  setTimeout(pollSyncStatus, 1600);
}

async function startSyncFrom(ip, port) {
  const mode = document.getElementById('sync-mode').value;
  document.getElementById('sync-ip').value = ip;
  const res = await api('/api/sync/start', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ ip, port: port || 8080, mode })
  });
  if (res.ok) {
    toast('Sync started from ' + ip);
    pollSyncStatus();
  }
}

async function startSyncFromInput() {
  const ip = document.getElementById('sync-ip').value.trim();
  const port = parseInt(document.getElementById('sync-port').value, 10) || 8080;
  if (!ip) return toast('Enter the other Switch IP address first');
  await startSyncFrom(ip, port);
}

async function cancelSync() {
  await api('/api/sync/cancel', { method: 'POST' });
  toast('Cancelling sync...');
}

function toggleAlarmRepeatUI() {
  const rep = document.getElementById('alm-repeat').checked;
  document.getElementById('alm-days-wrap').style.opacity = rep ? '1' : '0.45';
}

function setAlarmDaysPreset(mask) {
  document.getElementById('alm-repeat').checked = true;
  document.querySelectorAll('.alm-day').forEach(cb => {
    cb.checked = !!(mask & (1 << Number(cb.dataset.bit)));
  });
  toggleAlarmRepeatUI();
}

async function loadClockSettings() {
  try {
    const [a, w] = await Promise.all([api('/api/alarm'), api('/api/weather')]);
    if (a && a.ok) {
      document.getElementById('alm-enabled').checked = !!a.enabled;
      const hh = String(a.hour24 || 0).padStart(2, '0');
      const mm = String(a.minute || 0).padStart(2, '0');
      document.getElementById('alm-time').value = hh + ':' + mm;
      document.getElementById('alm-playlist').value = a.playlist_id || '';
      const vp = Math.round((a.volume || 0.75) * 100);
      document.getElementById('alm-vol').value = vp;
      document.getElementById('alm-vol-lbl').textContent = vp + '%';
      document.getElementById('alm-repeat').checked = !!a.repeat;
      const mask = a.days_mask || 0;
      document.querySelectorAll('.alm-day').forEach(cb => {
        cb.checked = !!(mask & (1 << Number(cb.dataset.bit)));
      });
      toggleAlarmRepeatUI();
      document.getElementById('alm-summary').textContent = a.enabled
        ? ('Armed: ' + a.time_12h + ' · ' + a.schedule_text + ' · ' + vp + '% Vol')
        : 'Alarm is OFF';
    }
    if (w && w.ok) {
      document.getElementById('wx-zip').value = w.zip_code || '';
      document.getElementById('wx-unit').value = w.use_celsius ? 'C' : 'F';
      const u = w.use_celsius ? '°C' : '°F';
      document.getElementById('wx-summary').textContent = w.valid
        ? ((w.location_name || w.zip_code) + ': ' + Math.round(w.temp) + u + ' · ' + w.condition_text +
           ' (H: ' + Math.round(w.temp_high) + '° L: ' + Math.round(w.temp_low) + '°)')
        : (w.status_message || 'Enter a zip code or city name (powered by Open-Meteo)');
    }
  } catch (e) {}
}

async function saveAlarm() {
  const parts = (document.getElementById('alm-time').value || '07:00').split(':');
  const hour24 = parseInt(parts[0], 10) || 0;
  const minute = parseInt(parts[1], 10) || 0;
  let days_mask = 0;
  document.querySelectorAll('.alm-day').forEach(cb => {
    if (cb.checked) days_mask |= (1 << Number(cb.dataset.bit));
  });
  const repeat = document.getElementById('alm-repeat').checked && days_mask !== 0;
  const payload = {
    enabled: document.getElementById('alm-enabled').checked,
    hour24, minute, repeat, days_mask,
    playlist_id: document.getElementById('alm-playlist').value,
    volume: Number(document.getElementById('alm-vol').value) / 100
  };
  const res = await api('/api/alarm', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify(payload)
  });
  if (res.ok) {
    toast('Alarm saved: ' + (res.enabled ? (res.time_12h + ' · ' + res.schedule_text) : 'OFF'));
    loadClockSettings();
  }
}

async function testAlarm() {
  await api('/api/alarm/test', { method: 'POST' });
  toast('Testing alarm on Switch!');
}

async function saveWeather() {
  const zip_code = document.getElementById('wx-zip').value.trim();
  const use_celsius = document.getElementById('wx-unit').value === 'C';
  const res = await api('/api/weather', {
    method: 'POST', headers: {'Content-Type':'application/json'},
    body: JSON.stringify({ zip_code, use_celsius })
  });
  if (res.ok) {
    toast(zip_code ? ('Fetching weather for ' + zip_code + '...') : 'Weather cleared');
    setTimeout(loadClockSettings, 1600);
  }
}

async function refreshWeather() {
  await api('/api/weather/refresh', { method: 'POST' });
  toast('Refreshing weather from Open-Meteo...');
  setTimeout(loadClockSettings, 1600);
}

let prevCardCount = -1;
async function pollStatus() {
  try {
    const s = await api('/api/status');
    if (!s || s.ok === false) return;
    statusData = s;

    document.getElementById('hdr-sub').textContent = 'Switch IP: ' + (s.ip || location.host);
    document.getElementById('hdr-play').textContent = s.playing ? ('▶ ' + (s.track_title || 'Playing')) : (s.paused ? '⏸ Paused' : 'Idle');
    const batEl = document.getElementById('hdr-bat');
    if (typeof s.battery_percent === 'number' && s.battery_percent >= 0) {
      batEl.style.display = 'inline-block';
      batEl.textContent = (s.battery_charging ? '⚡ ' : '🔋 ') + s.battery_percent + '%';
    }

    if (s.nfc) {
      document.getElementById('hdr-nfc').textContent = s.nfc.device_count > 0
        ? ('NFC: Ready (' + s.nfc.device_count + ')') : 'NFC: No Controller';
      document.getElementById('nfc-status-msg').textContent = s.nfc.status_message || '';
      document.getElementById('nfc-last-uid').textContent = s.nfc.last_uid || 'None';
    }

    const box = document.getElementById('nfc-live-box');
    const btn = document.getElementById('btn-pair-toggle');
    const hint = document.getElementById('pair-hint');
    if (s.pairing_active) {
      box.classList.add('pairing');
      btn.textContent = 'Cancel Pairing';
      btn.className = 'btn danger';
      hint.style.display = 'block';
    } else {
      box.classList.remove('pairing');
      btn.textContent = 'Tap Card to Program';
      btn.className = 'btn';
      hint.style.display = 'none';
    }

    // Remote Player updates
    document.getElementById('rp-playlist').textContent = s.playlist_name || 'NO PLAYLIST';
    document.getElementById('rp-track').textContent = s.track_title || 'Nothing Playing';
    document.getElementById('rp-artist').textContent = s.track_artist || '';
    document.getElementById('rp-state').textContent = s.playing ? 'Playing' : (s.paused ? 'Paused' : 'Stopped');
    document.getElementById('rp-playbtn').textContent = s.playing ? '⏸ Pause' : '▶ Play';
    document.getElementById('rp-pos').textContent = fmtTime(s.position_sec);
    document.getElementById('rp-dur').textContent = fmtTime(s.duration_sec);
    const pct = s.duration_sec > 0 ? Math.min(100, (s.position_sec / s.duration_sec) * 100) : 0;
    document.getElementById('rp-bar').style.width = pct + '%';

    const volPct = Math.round((s.volume || 0) * 100);
    document.getElementById('rp-vol').value = volPct;
    document.getElementById('rp-vol-lbl').textContent = volPct + '%';

    const repNames = ['Off', 'Playlist', 'Track'];
    document.getElementById('rp-repeat').textContent = 'Repeat: ' + repNames[s.repeat_mode || 0];
    document.getElementById('rp-shuffle').textContent = 'Shuffle: ' + (s.shuffle ? 'On' : 'Off');
    const sm = typeof s.screen_mode === 'number' ? s.screen_mode : (s.screen_dimmed ? 2 : 0);
    document.getElementById('rp-dim').textContent = sm === 1 ? '🌙 Night Dim' : (sm === 2 ? '☀ Wake Screen' : '🕒 Clock Mode');
    const castSt = document.getElementById('cast-status-txt');
    if (castSt) {
      castSt.textContent = s.cast_connected
        ? ('Casting to: ' + s.cast_device_name + ' (' + s.cast_device_ip + ')')
        : (s.cast_active ? (s.cast_status || 'Connecting...') : 'Output: Switch Speakers');
      const db = document.getElementById('btn-cast-disc');
      if (db) db.style.display = s.cast_active ? 'inline-block' : 'none';
    }

    if (prevCardCount !== -1 && s.card_count !== prevCardCount) {
      loadAll();
    }
    prevCardCount = s.card_count;
  } catch (e) {}
}

// Drag & drop setup
const dz = document.getElementById('mp3-dropzone');
dz.addEventListener('dragover', e => { e.preventDefault(); dz.classList.add('drag'); });
dz.addEventListener('dragleave', () => dz.classList.remove('drag'));
dz.addEventListener('drop', e => {
  e.preventDefault(); dz.classList.remove('drag');
  uploadFiles(e.dataTransfer.files);
});
document.getElementById('mp3-input').addEventListener('change', e => {
  uploadFiles(e.target.files);
  e.target.value = '';
});

initColorPicker();
loadAll();
pollStatus();
setInterval(() => {
  pollStatus();
  if (document.getElementById('tab-sync').classList.contains('active') || wasSyncing) {
    pollSyncStatus();
  }
}, 1200);
</script>
</body>
</html>
)HTML";
