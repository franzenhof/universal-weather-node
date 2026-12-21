// UWN-Link frame (docs/uwn-link.md): the reference frame the firmware checks its mbedtls AES-CCM against at the first use
// (src/uwn_link_run.cpp KAT_FRAME), made here by node's crypto from the documented layout - so the document, an independent AES-CCM
// implementation and the firmware's constants stay one thing. Also AES-CCM itself against RFC 3610 packet vector 1.
const test = require('node:test');
const assert = require('node:assert');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');

function ccm(key, nonce, aad, pt) {
  const c = crypto.createCipheriv('aes-128-ccm', key, nonce, { authTagLength: 8 });
  c.setAAD(aad, { plaintextLength: pt.length });
  const ct = Buffer.concat([c.update(pt), c.final()]);
  return { ct, tag: c.getAuthTag() };
}

// docs/uwn-link.md: 'U' 'L' | 1 | link ID (4, LE) | counter (4, LE) | encrypted payload | MIC (8); nonce = link ID LE, counter LE, 0x01, 4 x 0
function seal(key, linkId, counter, payload) {
  const hdr = Buffer.alloc(11);
  hdr.write('UL', 0, 'latin1'); hdr[2] = 1; hdr.writeUInt32LE(linkId, 3); hdr.writeUInt32LE(counter, 7);
  const nonce = Buffer.alloc(13);
  nonce.writeUInt32LE(linkId, 0); nonce.writeUInt32LE(counter, 4); nonce[8] = 1;
  const { ct, tag } = ccm(key, nonce, hdr, payload);
  return Buffer.concat([hdr, ct, tag]);
}

test('AES-CCM of node is the standard one (RFC 3610 packet vector 1)', () => {
  const r = ccm(Buffer.from('C0C1C2C3C4C5C6C7C8C9CACBCCCDCECF', 'hex'), Buffer.from('00000003020100A0A1A2A3A4A5', 'hex'), Buffer.from('0001020304050607', 'hex'),
    Buffer.from('08090A0B0C0D0E0F101112131415161718191A1B1C1D1E', 'hex'));
  assert.strictEqual(Buffer.concat([r.ct, r.tag]).toString('hex'), '588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0');
});

test('the reference frame of the firmware is the documented layout', () => {
  const frame = seal(Buffer.from('000102030405060708090a0b0c0d0e0f', 'hex'), 0x12345678, 7, Buffer.from('ABCDEFGHIJKLMNOP', 'latin1'));
  const src = fs.readFileSync(path.join(__dirname, '..', 'src', 'uwn_link_run.cpp'), 'utf8');
  const body = /KAT_FRAME\[\] = \{([^}]*)\}/.exec(src)[1];
  const bytes = Buffer.from([...body.matchAll(/0x([0-9a-f]{2})/gi)].map((m) => parseInt(m[1], 16)));
  assert.strictEqual(bytes.toString('hex'), frame.toString('hex'));
  assert.strictEqual(frame.toString('hex'), '554c017856341207000000e040bac10672177fafe9ac61325d1bd65f3216f362472f1a');
});
