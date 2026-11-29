const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const root = path.resolve(__dirname, "..");
const nodes = JSON.parse(fs.readFileSync(path.join(root, "integrations/node-red/fluxos_pager.json")));
const vectors = fs.readFileSync(path.join(root, "tests/fixtures/pager_vectors.inc"), "utf8");
const fixture = (name) => Buffer.from(vectors.match(new RegExp(`PAGER_VECTOR\\(${name},\\s*"([A-F0-9]+)"`))[1], "hex").toString("base64");
const context = new Map();
const settings = {
  TTN_APP_ID: "pager-test@tenant",
  PAGER_GATEWAY_TOKEN: "local-test-token",
  PAGER_BACKEND_URL: "http://127.0.0.1:5000",
};

let now = 1760000000000;
const invoke = (id, msg) => {
  const fn = nodes.find((item) => item.id === id);
  const output = vm.runInNewContext(`(function () { ${fn.func} })()`, {
    msg,
    env: { get: (key) => settings[key] },
    flow: { get: (key) => context.get(key), set: (key, value) => context.set(key, value) },
    node: { warn() {}, status() {} },
    Date: class extends Date { static now() { return now; } },
  }, { timeout: 2000 });
  return output === undefined ? undefined : JSON.parse(JSON.stringify(output));
};

const device = "pager-test";
const app = "pager-test";
const topic = `v3/${settings.TTN_APP_ID}/devices/${device}`;
const ids = { device_id: device, application_ids: { application_id: app } };
const uplink = () => ({
  topic: `${topic}/up`,
  payload: { end_device_ids: ids, received_at: new Date(now).toISOString(),
             uplink_message: { f_port: 10, frm_payload: fixture("PRESENCE") } },
});
const row = (overrides = {}) => ({
  lora_modem_id: device, establishment_id: "4294967299", entry_id: "9223372036854775807",
  status: "waiting", position: 2, groups: 7, wait_minutes: 9,
  nonce: 123, server_epoch: Math.floor(now / 1000),
  topic: `${topic}/down/replace`, body: { downlinks: [{ f_port: 10, frm_payload: fixture("WAIT_LARGE") }] },
  ...overrides,
});

function publish(downlink, statusCode = 200) {
  const poll = invoke("pager-poll", {});
  assert.ok(poll);
  assert.equal(invoke("pager-poll", {}), null); // one request in flight
  return invoke("pager-publish", { ...poll, statusCode, payload: { downlinks: Array.isArray(downlink) ? downlink : [downlink], errors: [] } });
}

if (process.argv[2] === "--replay") {
  const timeline = JSON.parse(fs.readFileSync(0, "utf8"));
  settings.TTN_APP_ID = timeline.app;
  now = timeline.steps[0].epoch * 1000;
  for (const presence of timeline.presences) {
    const deviceId = presence.device_id;
    const incoming = {
      topic: `v3/${settings.TTN_APP_ID}/devices/${deviceId}/up`,
      payload: {
        end_device_ids: { device_id: deviceId, application_ids: { application_id: settings.TTN_APP_ID } },
        received_at: new Date(now).toISOString(),
        uplink_message: { f_port: 10, frm_payload: presence.payload },
      },
    };
    const upstream = invoke("pager-up-validate", incoming);
    assert.ok(upstream);
    const { payload, ...decoded } = presence;
    invoke("pager-remember", { ...upstream, statusCode: 200, payload: decoded });
  }
  invoke("pager-broker-state", { status: { fill: "green", shape: "dot" } });
  const downlinks = [];
  for (const step of timeline.steps) {
    now = step.epoch * 1000;
    const [messages] = publish(step.snapshots);
    downlinks.push(messages.map((row) => ({
      device: row.topic.split("/")[3],
      hex: Buffer.from(JSON.parse(row.payload).downlinks[0].frm_payload, "base64").toString("hex"),
    })));
  }
  process.stdout.write(JSON.stringify(downlinks));
  process.exit(0);
}

const nodeIds = new Set(nodes.map(({ id }) => id));
for (const node of nodes) {
  for (const id of (node.wires || []).flat()) assert.ok(nodeIds.has(id), `broken wire: ${id}`);
}
assert.equal(invoke("pager-up-validate", { ...uplink(), topic: "v3/other/devices/pager-test/up" }), null);
const simulated = uplink();
simulated.payload.simulated = true;
assert.equal(invoke("pager-up-validate", simulated), null);
const msg = invoke("pager-up-validate", uplink());
assert.equal(msg.headers.Authorization, "Bearer local-test-token");
assert.deepEqual(JSON.parse(msg.payload), { device_id: device, f_port: 10, frm_payload: fixture("PRESENCE") });
const accepted = { ...msg, statusCode: 200, payload: { device_id: device, establishment_id: "4294967299", nonce: 123 } };
assert.deepEqual(invoke("pager-remember", accepted), {});
assert.equal(invoke("pager-remember", accepted), null); // duplicate presence
assert.equal(publish(row()), null); // broker offline
invoke("pager-broker-state", { status: { fill: "green", shape: "dot" } });
assert.equal(publish(row({ server_epoch: Math.floor(now / 1000) - 60 }))[0].length, 0);
assert.equal(publish(row({ nonce: 321 }))[0].length, 0);
assert.equal(publish(row({ establishment_id: "3" }))[0].length, 0);
assert.equal(publish(row())[0][0].topic, `${topic}/down/replace`);
now += 11000;
assert.equal(publish(row())[0].length, 0); // unchanged, although the timestamp was refreshed
invoke("pager-failed-validate", {
  topic: `${topic}/down/failed`,
  payload: { end_device_ids: ids, downlink_failed: { downlink: row().body.downlinks[0] } },
});
assert.equal(publish(row())[0].length, 1);
now += 11000;
invoke("pager-failed-validate", {
  topic: `${topic}/down/failed`,
  payload: { end_device_ids: ids, downlink_failed: { downlink: row().body.downlinks[0] } },
});
assert.equal(publish(row())[0].length, 0); // at most one retry for the same state
assert.equal(publish(row({ position: 1 }))[0].length, 1);
assert.equal(publish(row({ position: 3 }))[0].length, 0); // per-device minimum interval
now += 11000;
settings.PAGER_DRY_RUN = "1";
const dryRun = publish(row({ position: 3 }));
assert.deepEqual(dryRun[0], []);
assert.equal(dryRun[1][0].payload.simulado, true);
assert.equal(publish(row(), 503), null);
console.log("Fluxo Node-RED: origem TTN, sessão, deduplicação, falhas, limite e dry-run verificados.");
