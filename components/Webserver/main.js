function showMsg(type, text) {
    const box = document.getElementById('wifi-msg');
    if (!box) return;
    box.className = 'wifi-msg ' + (type === 'ok' ? 'success' : 'error');
    box.textContent = text;
    box.style.display = 'block';
    if (type !== 'ok') setTimeout(() => box.style.display = 'none', 5000);
}

function hideMsg() {
    const box = document.getElementById('wifi-msg');
    if (box) box.style.display = 'none';
}

function togglePass(id, el){
    const inp = document.getElementById(id);
    if(!inp) return;
    const show = inp.type === 'password';
    inp.type = show ? 'text' : 'password';
    el.classList.toggle('shown', show);
}

function scanWifi() {
    hideMsg();
    const btn = document.getElementById('scan-btn');
    const listDiv = document.getElementById('wifi-list');
    if (btn) { btn.disabled = true; btn.textContent = 'ĐANG QUÉT...'; }
    if (listDiv) {
        listDiv.style.display = 'block';
        listDiv.innerHTML = '<div class="scanning">Đang quét mạng WiFi...</div>';
    }

    fetch('/scan')
        .then(r => r.json())
        .then(data => {
            if (btn) { btn.disabled = false; btn.textContent = 'QUÉT WIFI'; }
            if (!data || !data.length) {
                listDiv.innerHTML = '<div class="no-wifi">Không tìm thấy mạng WiFi nào</div>';
                return;
            }

            let html = '<div class="wifi-list-title">Chọn mạng WiFi:</div>';
            data.forEach((ap, idx) => {
                const strength = ap.rssi > -60 ? '📶' : ap.rssi > -70 ? '📡' : '📉';
                const lock = ap.auth === 'OPEN' ? '🔓' : '🔒';
                const escSsid = ap.ssid.replace(/'/g, "\\'");
                html += `
<div class="wifi-item" onclick="selectWifi('${escSsid}', ${idx})">
  <div class="wifi-info">
    <span class="wifi-name">${strength} ${ap.ssid}</span>
    <span class="wifi-strength">${lock} ${ap.rssi} dBm</span>
  </div>
  <div id="pass-input-${idx}" class="wifi-pass-input" style="display:none;">
    <div class="pass-row">
      <div class="input-with-toggle">
        <input type="password" id="pass-${idx}" placeholder="Nhập mật khẩu"
               onkeypress="if(event.key==='Enter')connectFromList('${escSsid}', ${idx})">
        <span class="pass-toggle" onclick="event.stopPropagation(); togglePass('pass-${idx}', this)">
          <svg class="eye eye-open" viewBox="0 0 24 24"><path d="M12 5C7 5 2.73 8.11 1 12c1.73 3.89 6 7 11 7s9.27-3.11 11-7c-1.73-3.89-6-7-11-7Zm0 11a4 4 0 1 1 0-8 4 4 0 0 1 0 8Z"/><circle cx="12" cy="12" r="2.5"/></svg>
          <svg class="eye eye-closed" viewBox="0 0 24 24"><path d="M2 4.27 3.28 3 21 20.72 19.73 22l-3.4-3.4A12.5 12.5 0 0 1 12 19c-5 0-9.27-3.11-11-7a13.8 13.8 0 0 1 4.37-5.22L2 4.27ZM12 7a5 5 0 0 1 5 5c0 .82-.2 1.58-.54 2.25L9.75 7.54A5 5 0 0 1 12 7Zm10 5c-.58 1.31-1.5 2.5-2.63 3.5l1.42 1.42C22 15.8 23 14 23 12c-1.73-3.89-6-7-11-7-1.04 0-2.05.12-3 .34l1.66 1.66c.43-.13.88-.2 1.34-.2 2.76 0 5 2.24 5 5 0 .46-.07.9-.2 1.32l2.06 2.06A12.4 12.4 0 0 0 22 12Z"/></svg>
        </span>
      </div>
      <button class="btn-connect-small"
              onclick="connectFromList('${escSsid}', ${idx});event.stopPropagation()">KẾT NỐI</button>
    </div>
  </div>
</div>`;
            });
            listDiv.innerHTML = html;
            setTimeout(() => listDiv.scrollIntoView({ behavior: 'smooth', block: 'start' }), 100);
        })
        .catch(e => {
            if (btn) { btn.disabled = false; btn.textContent = 'QUÉT WIFI'; }
            showMsg('err', 'Lỗi quét: ' + e.message);
            if (listDiv) listDiv.innerHTML = '';
        });
}

function selectWifi(ssid, idx) {
    document.querySelectorAll('.wifi-pass-input').forEach(el => el.style.display = 'none');
    const block = document.getElementById(`pass-input-${idx}`);
    if (block) {
        block.style.display = 'block';
        const inp = document.getElementById(`pass-${idx}`);
        if (inp) inp.focus();
    }
    const ssidInput = document.getElementById('ssid');
    if (ssidInput) ssidInput.value = ssid;
}

function pollStatus(btn){
    let tries=0;
    const t=setInterval(()=>{
        fetch('/wifi_status')
          .then(r=>r.text())
          .then(state=>{
            if(state==='CONNECTING'){
              if(++tries>60){ clearInterval(t); if(btn){btn.disabled=false;btn.textContent='KẾT NỐI';} handleResult('TIMEOUT'); }
              return;
            }
            clearInterval(t);
            if(btn){btn.disabled=false;btn.textContent='KẾT NỐI';}
            handleResult(state);
          })
          .catch(()=>{
            clearInterval(t);
            if(btn){btn.disabled=false;btn.textContent='KẾT NỐI';}
            showMsg('err','Mất kết nối AP');
          });
    },500);
}

function connectFromList(ssid, idx){
  const passEl=document.getElementById(`pass-${idx}`);
  const password=passEl?passEl.value:'';
  const btn=document.querySelector(`#pass-input-${idx} .btn-connect-small`);
  hideMsg();
  if(btn){ btn.disabled=true; btn.textContent='Đang kết nối...'; }
  const body=new URLSearchParams({ssid,password}).toString();
  fetch('/wifi_connect',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body})
    .then(r=>r.text())
    .then(code=>{
      if(code==='CONNECTING'){ pollStatus(btn); }
      else { if(btn){btn.disabled=false;btn.textContent='KẾT NỐI';} handleResult(code); }
    })
    .catch(e=>{
      if(btn){btn.disabled=false;btn.textContent='KẾT NỐI';}
      showMsg('err','Lỗi mạng: '+e.message);
    });
}

function connectWiFi() {
    const ssidEl = document.getElementById('ssid');
    const passEl = document.getElementById('password');
    if (!ssidEl || !passEl) return;

    const ssid = ssidEl.value.trim();
    const password = passEl.value;
    if (!ssid) { showMsg('err', 'Vui lòng nhập SSID'); return; }

    hideMsg();
    const btn = document.getElementById('connect-btn');
    if (btn) { btn.disabled = true; btn.textContent = 'ĐANG KẾT NỐI...'; }

    const body = new URLSearchParams({ ssid, password }).toString();

    fetch('/wifi_connect', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body
    })
    .then(r => r.text())
    .then(code => {
        if (code === 'CONNECTING') {
            pollStatus(btn);
        } else {
            if (btn) { btn.disabled = false; btn.textContent = 'KẾT NỐI THỦ CÔNG'; }
            handleResult(code);
        }
    })
    .catch(e => {
        if (btn) { btn.disabled = false; btn.textContent = 'KẾT NỐI THỦ CÔNG'; }
        showMsg('err', 'Lỗi mạng: ' + e.message);
    });
}

function handleResult(code) {
    switch (code) {
        case 'CONNECTED':
            showMsg('ok', 'Kết nối thành công!');
            setTimeout(() => location.reload(), 2000);
            break;
        case 'WRONG_PASSWORD':
            showMsg('err', 'Sai mật khẩu WiFi.');
            break;
        case 'SSID_MISSING':
            showMsg('err', 'Thiếu SSID.');
            break;
        case 'TIMEOUT':
            showMsg('err', 'Timeout kết nối.');
            break;
        default:
            showMsg('err', 'Lỗi: ' + code);
    }
}

document.addEventListener('DOMContentLoaded', () => {
    const ssid = document.getElementById('ssid');
    const pass = document.getElementById('password');
    if (ssid) ssid.addEventListener('input', hideMsg);
    if (pass) pass.addEventListener('input', hideMsg);
});