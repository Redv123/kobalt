#pragma once

namespace kobalt::library {
// Self-contained so the browser never contacts another server. Keep the
// credential in a URL fragment until pairing, then only in this page's memory.
constexpr char transferPage[] = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Transfer books · Kobalt</title>
<style>
:root {
  color-scheme: light dark;
  --paper: #faf9f6; --ink: #1d2229; --muted: #596372; --line: #dedfdf;
  --card: white; --blue: #214fc6; --button: #214fc6; --accent: #e9efff;
  --dash: #acbbdf; --good: #176345; --error: #b33027;
}
@media (prefers-color-scheme: dark) {
  :root {
    --paper: #14171c; --ink: #f0efe9; --muted: #aab4c3; --line: #353c48;
    --card: #1b2029; --blue: #9ebcff; --accent: #243457; --dash: #50648f;
    --good: #83d6ae; --error: #ff9a8f;
  }
}
* {box-sizing: border-box}
[hidden] {display: none !important}
body {
  margin: 0 auto; max-width: 720px; padding: 0 24px 44px;
  font: 16px/1.5 system-ui, sans-serif; color: var(--ink); background: var(--paper);
}
header, .brand, .sending, .line, .title {display: flex; align-items: center; gap: 12px}
header, .line, .title {justify-content: space-between}
header {padding: 25px 0; border-bottom: 1px solid var(--line)}
.brand {font: 32px/1 Georgia, serif; letter-spacing: -1.5px; gap: 9px}
#connection, small, #total {font-size: 14px; color: var(--muted)}
#connection.paired {color: var(--good)}
#connection.paired::before {
  content: ""; display: inline-block; vertical-align: 2px; margin-right: 7px;
  width: 7px; height: 7px; border-radius: 50%; background: currentColor;
}
h1 {font: normal clamp(38px, 7vw, 56px)/1.08 Georgia, serif; letter-spacing: -.04em; margin: 44px 0 24px}
h2 {font-size: 17px; font-weight: 600; margin: 0}
p {margin: 0; color: var(--muted)}
form, #drop {border-radius: 18px; background: var(--card); padding: 32px}
form {border: 1px solid var(--line)}
label {display: block; font-size: 20px; font-weight: 600; margin-bottom: 4px}
form div {display: flex; gap: 12px; margin-top: 20px; flex-wrap: wrap}
button, input {font: inherit; border-radius: 10px; min-height: 48px; color: inherit}
input {background: var(--paper); border: 1px solid var(--line); padding: 8px 14px;
       width: 7em; font: bold 22px ui-monospace, monospace; letter-spacing: .22em; text-align: center}
button {border: 0; padding: 10px 24px; cursor: pointer; color: white; background: var(--button); font-weight: 600}
button:disabled {opacity: .6; cursor: wait}
button:hover {filter: brightness(1.15)}
button:focus-visible, input:focus-visible {outline: 3px solid var(--blue); outline-offset: 3px}
#warning, .failed small {color: var(--error)}
#warning:not(:empty) {margin-top: 14px}
#drop {text-align: center; border: 2px dashed var(--dash); padding: 38px 12px}
#drop.over {background: var(--accent); border-color: var(--blue)}
#drop svg {display: block; margin: 0 auto 15px; color: var(--blue)}
#drop h2 {font-size: 21px; margin-bottom: 5px}
#choose {margin-top: 22px}
#queue {margin-top: 30px}
.title {padding-bottom: 10px}
#total {font-variant-numeric: tabular-nums}
ol {list-style: none; margin: 0; padding: 0}
li {padding: 16px 0; border-top: 1px solid var(--line)}
.info {min-width: 0; flex: 1; overflow-wrap: anywhere}
.name {display: block; font-weight: 550; unicode-bidi: isolate}
li button {padding: 4px 8px; background: transparent; color: var(--blue); font-size: 14px}
progress {accent-color: var(--blue); width: 100%; height: 6px; display: block; margin-top: 8px}
.sent small {color: var(--good)}
footer {margin-top: 24px; border-top: 1px solid var(--line); padding-top: 18px; font-size: 15px; color: var(--muted)}
@media (max-width: 480px) {
  body {padding: 0 18px 30px}
  header {padding: 20px 0}
  h1 {margin-top: 30px}
  form {padding: 20px}
  form div > * {flex: auto}
  #drop {padding: 28px 12px}
}
@media (pointer: coarse) {
  #drop h2 {display: none}
}
</style>
</head>
<body>
<header>
  <div class="brand">
    <svg aria-hidden="true" width="27" height="29" viewBox="0 0 27 29" fill="currentColor">
      <path d="M0 0h27v3H0zM0 5h27v3H0zM0 10h27v3H0zM0 15h27v3H0zM0 20h27v3H0zM0 25h19v3H0z"/>
    </svg>
    Kobalt
  </div>
  <span id="connection" role="status">Local transfer</span>
</header>
<main>
<h1>Transfer books</h1>
<noscript>Turn on JavaScript in your browser to transfer books.</noscript>
<form id="pair" hidden>
  <label for="code">Pair with your reader</label>
  <p>Enter the four-digit PIN shown on your reader.</p>
  <div>
    <input id="code" inputmode="numeric" autocomplete="off" placeholder="0000"
           pattern="[0-9]{4}" maxlength="4" required aria-label="PIN">
    <button id="connect" type="submit">Connect</button>
  </div>
  <p id="warning" role="alert"></p>
</form>
<div id="transfer" hidden>
  <section id="drop">
    <svg aria-hidden="true" width="72" height="66" viewBox="0 0 72 66" fill="none">
      <circle cx="36" cy="33" r="32" fill="var(--accent)"/>
      <g stroke="currentColor" stroke-linecap="round" stroke-linejoin="round" stroke-width="2.3">
        <path d="M36 34V15m-7 7 7-7 7 7"/>
        <path d="M36 49c-6-4-12-5-19-4V29c5-1 9 0 13 1m6 19c6-4 12-5 19-4V29c-5-1-9 0-13 1m-6 10v9"/>
      </g>
    </svg>
    <h2>Drop your books here</h2>
    <p>DRM-free EPUB and KEPUB · <span style="white-space:nowrap">Up to 200 MB each</span></p>
    <input id="files" type="file" multiple hidden accept=".epub,.epub3,application/epub+zip,application/x-kobo-epub+zip">
    <button id="choose" type="button">Choose books</button>
  </section>
  <section id="queue" hidden>
    <div class="title"><h2>Transfers</h2><span id="total" role="status"></span></div>
    <ol id="list"></ol>
  </section>
  <footer id="hint">Keep this page open while books transfer. When finished, tap <strong>Done</strong> on your reader.</footer>
</div>
</main>
<script>
'use strict';
const byId = id => document.getElementById(id);
const form = byId('pair'), code = byId('code'), connect = byId('connect');
const connection = byId('connection'), warning = byId('warning');
const drop = byId('drop'), files = byId('files'), list = byId('list');
const lost = 'Check that your reader is still on the transfer screen and on the same Wi-Fi network.';
let token = '';
async function pair(secret) {
  warning.textContent = '';
  connect.disabled = true;
  connection.textContent = 'Connecting…';
  try {
    const headers = secret ? {Authorization: 'Bearer ' + secret} : {'X-Kobalt-Code': code.value};
    const response = await fetch('/pair', {method: 'POST', headers, cache: 'no-store'});
    const answer = await response.text();
    if (!response.ok || !/^[0-9a-f]{32}$/.test(answer)) {
      warning.textContent = response.ok ? lost : answer;
      return;
    }
    token = answer;
    code.value = '';
    connection.textContent = 'Paired with reader';
    connection.className = 'paired';
    byId('transfer').hidden = false;
  } catch {
    warning.textContent = lost;
  } finally {
    connect.disabled = false;
    form.hidden = !!token;
    if (!token) connection.textContent = 'Local transfer';
  }
}
form.onsubmit = event => {
  event.preventDefault();
  pair('');
};
const pending = [];
let busy = false, sent = 0, bytes = 0;
const size = n => n < 100000 ? Math.ceil(n / 1000) + ' KB' : (n / 1000000).toFixed(1) + ' MB';
function updateTotal() {
  byId('total').textContent = sent + ' of ' + list.childElementCount + ' sent · ' + size(bytes);
}
function enqueue(file) {
  const item = document.createElement('li');
  item.innerHTML = '<div class="line"><div class="info"><span class="name"></span><small></small></div>' +
                   '<button hidden type="button">Retry</button></div><progress hidden max="100" aria-label="Upload progress"></progress>';
  const name = item.querySelector('.name'), status = item.querySelector('small');
  const retry = item.querySelector('button'), bar = item.querySelector('progress');
  name.textContent = file.name;
  list.appendChild(item);
  byId('queue').hidden = false;
  updateTotal();
  function fail(message, canRetry) {
    item.className = 'failed';
    status.textContent = message;
    retry.hidden = !canRetry;
  }
  if (!file.size || file.size > 200000000) return fail('Choose a book between 1 byte and 200 MB.');
  if (!/\.epub3?$/i.test(file.name) || /\.txt\.epub$/i.test(file.name))
    return fail('Choose an EPUB or KEPUB book.');
  // Retrying a lost reply must identify the same queue item.
  const uploadId = Array.from(crypto.getRandomValues(new Uint8Array(16)),
                              n => n.toString(16).padStart(2, '0')).join('');
  function queue() {
    item.className = '';
    retry.hidden = true;
    status.textContent = size(file.size) + ' · Waiting';
    pending.push(upload);
    run();
  }
  function upload() {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/upload');
    xhr.setRequestHeader('Authorization', 'Bearer ' + token);
    xhr.setRequestHeader('X-Kobalt-Upload', uploadId);
    xhr.setRequestHeader('X-Kobalt-Name', encodeURIComponent(file.name));
    bar.value = 0;
    bar.hidden = false;
    status.textContent = 'Sending…';
    xhr.upload.onprogress = event => {
      if (!event.lengthComputable) return;
      bar.value = Math.floor(event.loaded * 100 / event.total);
      status.textContent = bar.value === 100 ? 'Checking book…' : size(file.size) + ' · ' + bar.value + '%';
    };
    xhr.onload = () => {
      if (xhr.status !== 201) {
        fail(xhr.responseText || lost, ![400, 413, 422].includes(xhr.status));
        return;
      }
      name.textContent = xhr.responseText;
      item.className = 'sent';
      status.textContent = '✓ Sent · ' + size(file.size);
      retry.onclick = null;
      sent++;
      bytes += file.size;
      updateTotal();
    };
    xhr.onerror = () => fail(lost, true);
    xhr.onloadend = () => {
      bar.hidden = true;
      busy = false;
      run();
    };
    xhr.send(file);
  }
  retry.onclick = queue;
  queue();
}
function run() {
  if (busy || !pending.length) return;
  busy = true;
  pending.shift()();
}
byId('choose').onclick = () => files.click();
files.onchange = () => {
  Array.from(files.files).forEach(enqueue);
  files.value = '';
};
document.ondragover = event => {
  event.preventDefault();
  if (token) drop.classList.add('over');
};
document.ondragleave = event => {
  if (!event.relatedTarget) drop.classList.remove('over');
};
document.ondrop = event => {
  event.preventDefault();
  drop.classList.remove('over');
  if (token) Array.from(event.dataTransfer.files).forEach(enqueue);
};
if (/^#[0-9a-f]{32}$/.test(location.hash)) {
  const secret = location.hash.slice(1);
  history.replaceState(null, '', '/');
  pair(secret);
} else {
  form.hidden = false;
}
</script>
</body>
</html>
)HTML";
} // namespace kobalt::library
