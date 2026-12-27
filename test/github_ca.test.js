// The verified TLS connections (the GitHub release record for Install now, the TTN network sensors) check the server
// against ESP-IDF's root bundle (useBuiltinCACertBundle(), CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL). The chains
// the hosts served on 2026-12-27 must end at a root of that bundle: api.github.com moved to Let's Encrypt on 2026-12-26
// (YE2 <- Root YE <- ISRG Root X2 <- ISRG Root X1, GitHub #22), github.com chains to Sectigo / USERTrust, TTN to ISRG.
// Signatures only: the leaf certificates in the fixtures expire, the chain of issuers is what the bundle must cover.
// The bundle's source (cacrt_all.pem) comes with the ESP-IDF package of PlatformIO; without it the test is skipped.
const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { X509Certificate } = require('node:crypto');

const pemBlocks = (text) => (text.match(/-----BEGIN CERTIFICATE-----[\s\S]*?-----END CERTIFICATE-----/g) || []).map((p) => new X509Certificate(p));
const BUNDLE = path.join(os.homedir(), '.platformio', 'packages', 'framework-espidf', 'components', 'mbedtls', 'esp_crt_bundle', 'cacrt_all.pem');
const have = fs.existsSync(BUNDLE);

function endsAt(chainFile, roots) {
  const chain = pemBlocks(fs.readFileSync(path.join(__dirname, 'fixtures', chainFile), 'utf8'));
  assert.ok(chain.length >= 2, chainFile + ' has a chain');
  for (let i = 0; i + 1 < chain.length; i++) {   // the served chain itself links up
    assert.ok(chain[i].checkIssued(chain[i + 1]) && chain[i].verify(chain[i + 1].publicKey), chainFile + ' link ' + i);
  }
  // some certificate of the chain is signed by a root of the bundle (mbedTLS stops at the first trusted issuer)
  return chain.some((c) => roots.some((r) => c.checkIssued(r) && c.verify(r.publicKey)));
}

test('GitHub and TTN chains end at a root of ESP-IDF\'s bundle', { skip: !have && 'ESP-IDF package not installed' }, () => {
  const roots = pemBlocks(fs.readFileSync(BUNDLE, 'utf8'));
  assert.ok(roots.length > 100, 'the full bundle');
  for (const f of ['chain-api.github.com-2026-12-27.pem', 'chain-github.com-2026-12-27.pem', 'chain-eu1.cloud.thethings.network-2026-12-27.pem']) {
    assert.ok(endsAt(f, roots), f);
  }
  // GitHub's earlier roots alone (the bundle of 4.2.1) do not cover the Let's Encrypt chain: the bug of GitHub #22
  const old = roots.filter((r) => /CN=(Sectigo Public Server Authentication Root [ER]46|USERTrust (ECC|RSA) Certification Authority|DigiCert Global Root G2)/.test(r.subject));
  assert.strictEqual(old.length, 5);
  assert.ok(!endsAt('chain-api.github.com-2026-12-27.pem', old));
});
