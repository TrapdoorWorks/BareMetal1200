// SPDX-License-Identifier: GPL-2.0-only
// node mcp/test.mjs : the server against a pretend A1200
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const seen = [];
const fake = createServer((req, res) => {
  seen.push(`${req.method} ${req.url} ${req.headers['x-password']}`);
  if (req.url.startsWith('/v1/machine:readmem')) {
    res.writeHead(200, { 'Content-Type': 'application/octet-stream' });
    return res.end(Buffer.from([0x11, 0x14, 0, 0xff]));
  }
  res.writeHead(req.url === '/v1/info' ? 200 : 409, { 'Content-Type': 'application/json' });
  res.end('{"errors":[]}');
});
await new Promise((r) => fake.listen(0, '127.0.0.1', r));
const server = spawn(process.execPath, [fileURLToPath(new URL('server.mjs', import.meta.url))], {
  env: { ...process.env, A1200_HOST: `127.0.0.1:${fake.address().port}`, A1200_PASSWORD: 'test-password' },
});
let out = '';
server.stdout.on('data', (d) => (out += d));
const calls = [
  ['initialize', {}], ['tools/list', {}],
  ['tools/call', { name: 'a1200_info' }],
  ['tools/call', { name: 'a1200_insert', arguments: { drive: 'df0', image: 'My Disk #1.adf' } }],
  ['tools/call', { name: 'a1200_insert', arguments: { drive: 'df0', image: '../secret' } }],
  ['tools/call', { name: 'a1200_read_memory', arguments: { address: 0xf80000, length: 4 } }],
  ['nonsense', {}],
  ['tools/call', { name: 'a1200_checkpoint', arguments: { drive: 'hd0', size: 64 } }],
  ['tools/call', { name: 'a1200_checkpoint', arguments: { drive: 'hd1' } }],
  ['tools/call', { name: 'a1200_revert', arguments: { drive: 'hd0' } }],
  ['tools/call', { name: 'a1200_merge', arguments: { drive: 'hd0' } }],
  ['tools/call', { name: 'a1200_merge', arguments: { drive: 'df0' } }],
];
calls.forEach(([method, params], id) => server.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n'));
server.stdin.end('not json\n');
await new Promise((r) => server.on('close', r));
fake.close();
const answers = out.trim().split('\n').map(JSON.parse);
assert.equal(answers.length, calls.length);
assert.ok(answers[1].result.tools.length > 10);
assert.equal(answers[2].result.isError, false);
assert.equal(answers[3].result.isError, true);                     // 409 from the machine
assert.match(answers[4].result.content[0].text, /bad image/);
assert.equal(answers[5].result.content[0].text, '111400ff');
assert.equal(answers[6].error.code, -32601);
assert.match(answers[11].result.content[0].text, /bad drive/);
assert.deepEqual(seen, [
  'GET /v1/info test-password',
  'PUT /v1/drives/df0:mount?image=My%20Disk%20%231.adf test-password',
  'GET /v1/machine:readmem?address=0xf80000&length=4 test-password',
  'PUT /v1/drives/hd0:checkpoint?size=64 test-password',
  'PUT /v1/drives/hd1:checkpoint test-password',
  'PUT /v1/drives/hd0:revert test-password',
  'PUT /v1/drives/hd0:merge test-password',
]);
console.log('mcp: all passed');
