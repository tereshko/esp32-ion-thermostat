const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(__dirname, '../panel-fw/src/panel_update.cpp'), 'utf8');
const pageScript = source.match(/<script>([\s\S]*?)<\/script>/);
assert.ok(pageScript, 'The OTA page must include its upload script');

function submitFirmware() {
  const firmware = { name: 'firmware.bin', size: 640 };
  const password = { value: '  0123456789ABCDEF  ' };
  const button = { disabled: false };
  const progress = { hidden: true, value: 0 };
  const status = { textContent: '' };
  const requests = [];
  const form = { querySelector: () => button };
  const elements = {
    '#update': form,
    '#status': status,
    '#progress': progress,
    '#password': password,
    '#firmware': { files: [firmware] },
  };

  class FormData {
    fields = new Map();
    append(name, value) { this.fields.set(name, value); }
  }

  class XMLHttpRequest {
    upload = {};
    headers = new Map();
    open(method, url) {
      this.method = method;
      this.url = url;
    }
    setRequestHeader(name, value) { this.headers.set(name, String(value)); }
    send(body) {
      this.body = body;
      requests.push(this);
    }
  }

  vm.runInNewContext(pageScript[1], {
    document: { querySelector: selector => elements[selector] },
    FormData,
    XMLHttpRequest,
  });
  let prevented = false;
  form.onsubmit({ preventDefault() { prevented = true; } });
  assert.ok(prevented);
  assert.equal(requests.length, 1);
  return { button, progress, status, firmware, request: requests[0] };
}

test('OTA page sends the selected app, its size and the normalized session code', () => {
  const { button, progress, status, firmware, request } = submitFirmware();
  assert.equal(request.method, 'POST');
  assert.equal(request.url, '/firmware');
  assert.equal(request.headers.get('X-Panel-Key'), '0123456789abcdef');
  assert.equal(request.headers.get('X-Firmware-Size'), '640');
  assert.equal(request.body.fields.get('firmware'), firmware);
  assert.equal(button.disabled, true);
  assert.equal(progress.hidden, false);
  assert.equal(progress.value, 0);
  assert.equal(status.textContent, 'Uploading...');
});

test('OTA page updates progress and keeps uploading disabled during verification', () => {
  const { button, progress, status, request } = submitFirmware();
  request.upload.onprogress({ lengthComputable: false, loaded: 200, total: 0 });
  assert.equal(progress.value, 0);
  request.upload.onprogress({ lengthComputable: true, loaded: 160, total: 640 });
  assert.equal(progress.value, 25);
  request.upload.onload();
  assert.equal(status.textContent, 'Verifying firmware...');
  assert.equal(button.disabled, true);
});

test('OTA page shows the server message and only allows retry after rejection', () => {
  for (const response of [
    { status: 403, responseText: 'Check the temporary password' },
    { status: 200, responseText: 'Firmware verified. The panel is restarting.' },
  ]) {
    const { button, status, request } = submitFirmware();
    Object.assign(request, response);
    request.onload();
    assert.equal(status.textContent, response.responseText);
    assert.equal(button.disabled, response.status === 200);
  }
});

test('OTA page allows retry after a lost connection', () => {
  const { button, status, request } = submitFirmware();
  request.onerror();
  assert.equal(button.disabled, false);
  assert.equal(status.textContent, 'Connection interrupted. Check the panel before retrying.');
});
