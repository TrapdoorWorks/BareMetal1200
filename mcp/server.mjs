#!/usr/bin/env node
// SPDX-License-Identifier: GPL-2.0-only
// An MCP server for BareMetal1200's network API: see README.md. No dependencies; Node 18 or later.
import { createInterface } from 'node:readline';
import { pathToFileURL } from 'node:url';

const string = (description) => ({ type: 'string', description });
const integer = (description) => ({ type: 'integer', description });
const drive = string('df0, df1, df2 or df3');
const hard = string('hd0 or hd1');

function one(value, pattern, what) {
  if (typeof value !== 'string' || !pattern.test(value)) throw new Error(`bad ${what}`);
  return value;
}
const q = encodeURIComponent;
const df = (a) => one(a.drive, /^df[0-3]$/, 'drive');
const hd = (a) => one(a.drive, /^hd[01]$/, 'drive');
const named = (a) => q(one(a.name, /^(?!\.\.)[^/\\]+$/, 'name'));
const count = (value, fallback) => (Number.isInteger(value) && value >= 0 ? value : fallback);

// name: what it says, its arguments (all required unless in "optional"), and the request it makes
export const tools = {
  a1200_info: ['What is running: version, configuration, state', {}, () => ['GET', '/v1/info']],
  a1200_reset: ['Reset the Amiga (memory, hard drive and DF0 are kept)', {}, () => ['PUT', '/v1/machine:reset']],
  a1200_power_off: ['Stop the Amiga on the settings screen; unsaved work is lost', {}, () => ['PUT', '/v1/machine:poweroff']],
  a1200_power_on: ['Start the Amiga from cold', {}, () => ['PUT', '/v1/machine:poweron']],
  a1200_drives: ['What is in the floppy drives, and each hard drive with its checkpoint', {}, () => ['GET', '/v1/drives']],
  a1200_checkpoint: ['Take a checkpoint of a hard drive (a fixed VHD): later writes go to a side file. The Amiga must be powered off; poll a1200_drives until not busy',
    { drive: hard, size: integer('room for changes in MB, 4 to 4095; 256 if left out') },
    (a) => ['PUT', `/v1/drives/${hd(a)}:checkpoint${Number.isInteger(a.size) ? `?size=${a.size}` : ''}`], ['size']],
  a1200_revert: ['Throw away everything written to a hard drive since its checkpoint; cannot be undone. The Amiga must be powered off',
    { drive: hard }, (a) => ['PUT', `/v1/drives/${hd(a)}:revert`]],
  a1200_merge: ['Write a checkpoint into the hard drive for good; cannot be undone. The Amiga must be powered off; poll a1200_drives until not busy',
    { drive: hard }, (a) => ['PUT', `/v1/drives/${hd(a)}:merge`]],
  a1200_floppies: ['The floppy images that can be inserted', {}, () => ['GET', '/v1/floppies']],
  a1200_insert: ['Put a floppy image in a drive', { drive, image: string('a file name from a1200_floppies') },
    (a) => ['PUT', `/v1/drives/${df(a)}:mount?image=${q(one(a.image, /^(\/Amiga\/floppies\/)?(?!\.\.)[^/\\]+$/, 'image'))}`]],
  a1200_eject: ['Empty a floppy drive', { drive, discard: { type: 'boolean', description: 'throw away changes that cannot be saved' } },
    (a) => ['PUT', `/v1/drives/${df(a)}:remove${a.discard === true ? '?discard=1' : ''}`], ['discard']],
  a1200_configs: ['The named configurations', {}, () => ['GET', '/v1/configs']],
  a1200_config: ['One configuration, every setting', { name: string('its name') }, (a) => ['GET', `/v1/configs/${named(a)}`]],
  a1200_start_config: ['Switch to a configuration', { name: string('its name') }, (a) => ['PUT', `/v1/configs/${named(a)}:start`]],
  a1200_log: ['The log that goes to the serial port (developer=on)', { from: integer('position returned by the last call') },
    (a) => ['GET', `/v1/debug/log?from=${count(a.from, 0)}`], ['from']],
  a1200_status: ['Timing of each job and network counters (developer=on)', {}, () => ['GET', '/v1/debug/status']],
  a1200_read_memory: ['Read Amiga memory, as hex (developer=on)', { address: integer('Amiga address'), length: integer('bytes, at most 4096') },
    (a) => ['GET', `/v1/machine:readmem?address=0x${count(a.address, 0).toString(16)}&length=${Math.min(count(a.length, 16) || 16, 4096)}`]],
};

export async function call(name, args, { host, password, fetchFn = fetch }) {
  const tool = tools[name];
  if (!tool) throw new Error(`no such tool: ${name}`);
  if (!host || !password) throw new Error('set A1200_HOST and A1200_PASSWORD');
  const [method, path] = tool[2](args ?? {});
  const response = await fetchFn(`http://${host}${path}`, {
    method, headers: { 'X-Password': password }, signal: AbortSignal.timeout(15000), redirect: 'error',
  });
  const type = response.headers.get('content-type') ?? '';
  const text = type.includes('octet-stream')
    ? Buffer.from(await response.arrayBuffer()).toString('hex')
    : await response.text();
  return { content: [{ type: 'text', text: text || `HTTP ${response.status}` }], isError: !response.ok };
}

export async function handle(message, settings) {
  const { id, method, params } = message;
  if (id === undefined) return null;                   // a notification
  const reply = (result) => ({ jsonrpc: '2.0', id, result });
  if (method === 'initialize') {
    return reply({ protocolVersion: params?.protocolVersion ?? '2025-06-18', capabilities: { tools: {} },
      serverInfo: { name: 'a1200', version: '0.1.0' } });
  }
  if (method === 'ping') return reply({});
  if (method === 'tools/list') {
    return reply({ tools: Object.entries(tools).map(([name, [description, properties, , optional = []]]) => ({
      name, description,
      inputSchema: { type: 'object', properties, required: Object.keys(properties).filter((k) => !optional.includes(k)) },
    })) });
  }
  if (method === 'tools/call') {
    try {
      return reply(await call(params?.name, params?.arguments, settings));
    } catch (error) {
      return reply({ content: [{ type: 'text', text: String(error.message ?? error) }], isError: true });
    }
  }
  return { jsonrpc: '2.0', id, error: { code: -32601, message: 'method not found' } };
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) {
  const settings = { host: process.env.A1200_HOST, password: process.env.A1200_PASSWORD };
  for await (const line of createInterface({ input: process.stdin })) {
    let message;
    try { message = JSON.parse(line); } catch { continue; }
    const answer = await handle(message, settings);
    if (answer) process.stdout.write(JSON.stringify(answer) + '\n');
  }
}
