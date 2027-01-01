/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The script of h6/api/page.html, run against a few lines of pretend browser and pretend machine: that it parses, logs
 * in, lists, saves settings in the form config_h6.c reads, and changes disks with the right calls. It says nothing
 * about how the page looks.
 */
"use strict";
const fs = require("fs");
const path = require("path");
const assert = require("assert");

const html = fs.readFileSync(path.join(__dirname, "..", "h6", "api", "page.html"), "utf8");
const script = html.match(/<script>([\s\S]*)<\/script>/)[1];
assert(!/innerHTML|outerHTML|insertAdjacentHTML|document\.write|\beval\(/.test(script), "markup from data");
assert(!/(src|href)\s*=\s*["']?(https?:)?\/\//.test(html), "something from elsewhere");

class Element {
    constructor(tag) { this.tag = tag; this.children = []; this.text = ""; this.value = ""; }
    appendChild(c) { this.children.push(c); return c; }
    set textContent(t) { this.text = String(t); this.children = []; }
    get textContent() { return this.text + this.children.map((c) => c.textContent).join(""); }
    all(test, found = []) {
        if (test(this))
            found.push(this);
        this.children.forEach((c) => c.all(test, found));
        return found;
    }
}
const ids = { note: new Element("div"), view: new Element("div"), state: new Element("span") };
const document = {
    createElement: (t) => new Element(t),
    createTextNode: (t) => { const e = new Element("#text"); e.text = t; return e; },
    getElementById: (id) => ids[id] || null
};
const window = {
    sessionStorage: { getItem: () => "", setItem: () => {}, removeItem: () => {} },
    setTimeout: () => 0, clearTimeout: () => {}, confirm: () => true, prompt: () => "Copy"
};

const calls = [];
const machine = {
    drives: [{ name: "df0", image: "floppies/Game disk1.adf", writable: true, busy: false },
             { name: "df1", image: "", writable: false, busy: false }],
    hard: undefined,
    configs: [{ name: "A1200 <b>", default: true, running: true }],
    text: "# mine\r\nkickstart=roms/kick31.rom\r\nfloppyclick=on\r\ndf0=floppies/Game disk1.adf\r\nsharedboot=no\r\n"
};
async function fetch(url, options) {
    calls.push({ method: options.method, url, body: options.body });
    const answer = (status, data) => ({ ok: status === 200, status, json: async () => data });
    if (options.headers["X-Password"] !== "right")
        return answer(403, { errors: ["wrong or missing password"] });
    if (url === "/v1/info")
        return answer(200, { config: "A1200 <b>", state: machine.state || "running", capabilities: ["info"], errors: [] });
    if (url === "/v1/settings")
        return answer(200, { timezone: -300, hostname: "a1200", ssid: "home", passphraseSet: true, api: true, ftp: false,
                             passwordSet: true, keySet: false, errors: [] });
    if (machine.noStick && /^\/v1\/(configs|roms|hardfiles|shared|floppies|cdroms)/.test(url))
        return answer(409, { errors: ["there is no stick"] });
    if (url === "/v1/hardfiles:job")
        return answer(200, { busy: false, percent: 0, message: "Done.", errors: [] });
    if (url === "/v1/configs")
        return answer(200, { configs: machine.configs, errors: [] });
    if (url === "/v1/drives")
        return answer(200, { drives: machine.drives.map((d) => ({ ...d })), hardDrives: machine.hard, cdDrive: machine.cd, errors: [] });
    if (url === "/v1/floppies")
        return answer(200, { floppies: ["Game disk1.adf", "Game disk2.adf"], errors: [] });
    if (url === "/v1/roms")
        return answer(200, { roms: ["roms/kick31.rom"], errors: [] });
    if (url === "/v1/shared")
        return answer(200, { shared: ["/Amiga/shared", "/"], errors: [] });
    if (url === "/v1/hardfiles" || url === "/v1/cdroms")
        return answer(200, { [url.slice(4)]: [], errors: [] });
    if (options.method === "GET" && url.startsWith("/v1/configs/"))
        return answer(200, { name: "x", text: machine.text, errors: [] });
    if (options.method === "PUT" && url.startsWith("/v1/drives/df")) {
        const d = Number(url[13]);
        const image = url.includes(":mount") ? "floppies/" + decodeURIComponent(url.split("image=")[1]) : "";
        machine.drives[d].image = image;
    }
    if (options.method === "PUT" && url.startsWith("/v1/configs/") && options.body)
        machine.text = options.body;
    return answer(200, { errors: [] });
}

const page = new Function("document", "window", "fetch",
    script + "\nreturn { start: start, parseConfig: parseConfig, formatConfig: formatConfig, nextDisk: nextDisk, " +
    "settings: function () { return edit; } };")(document, window, fetch);

const settle = () => new Promise((r) => setTimeout(r, 20));
const buttons = (label) => ids.view.all((e) => e.tag === "button" && e.textContent === label);
async function press(label, which = 0, root = ids.view) {
    const b = root.all((e) => e.tag === "button" && e.textContent === label)[which];
    assert(b, "no button " + label);
    assert(!b.disabled, label + " is off");
    b.onclick();
    await settle();
}

(async () => {
    await settle();
    assert(ids.view.all((e) => e.tag === "input" && e.type === "password").length === 1);
    await page.start("wrong");
    assert(/password/.test(ids.note.textContent) && buttons("Settings...").length === 0);
    /* with the stick gone the password is still right, and the page is there */
    machine.noStick = true;
    await page.start("right");
    await settle();
    assert(ids.view.all((e) => e.tag === "input" && e.type === "password").length === 0);
    assert(ids.view.textContent.includes("There is no USB stick"));
    await press("Machine");
    assert(buttons("Restart A1200").length === 1);
    await page.start("wrong");
    assert(/password/.test(ids.note.textContent));
    machine.noStick = false;
    await page.start("right");
    await settle();
    await press("Configs");
    assert(ids.view.textContent.includes("A1200 <b>"));
    ["Restart", "Stop", "Settings...", "Clear default", "Duplicate...", "Rename...", "Delete...", "New..."].forEach((l) =>
        assert(buttons(l).length === 1, l));

    /* the running Amiga's drives: the next disk goes in and is saved */
    calls.length = 0;
    await press("Next disk");
    assert(calls[0].url === "/v1/drives/df0:mount?image=Game%20disk2.adf");
    assert(calls[1].method === "PUT" && calls[1].body.includes("df0=floppies/Game disk2.adf\n"));
    assert(calls[1].url === "/v1/configs/A1200%20%3Cb%3E");
    await press("Eject");
    assert(machine.drives[0].image === "" && machine.text.includes("df0=\n"));

    /* settings: the tabs, Cancel discards, OK saves and puts the disks in */
    await press("Settings...");
    ["System", "Drives", "Sound", "Network", "OK", "Cancel", "Apply"].forEach((l) => assert(buttons(l).length === 1, l));
    /* nothing but the settings while they are open */
    ["Configs", "Storage", "Machine"].forEach((l) => assert(buttons(l).length === 0, l));
    page.settings().video = "ntsc";
    calls.length = 0;
    await press("Cancel");
    assert(calls.length === 0 && ids.note.textContent === "Not saved.");
    await press("Settings...");
    page.settings().df1 = "floppies/Game disk1.adf";
    page.settings().video = "ntsc";
    calls.length = 0;
    await press("OK");
    assert(calls[0].method === "PUT" && calls[0].body.includes("video=ntsc\n"));
    assert(calls[1].url === "/v1/drives/df1:mount?image=Game%20disk1.adf");
    assert(page.settings() === null);

    /* another disc goes into the running Amiga too, if it has the drive; else it is for the next start */
    await press("Settings...");
    page.settings().cd = "/Amiga/cdroms/One.iso";
    calls.length = 0;
    await press("OK");
    assert(calls[0].body.endsWith("cd=/Amiga/cdroms/One.iso\n") && !calls.some((c) => c.url.includes("cd0")));
    assert(ids.note.textContent.includes("CD0 changes at the next start"));

    /* an extended ROM is still there after a disk is changed, and can be chosen and taken out */
    machine.text = "kickstart=roms/aros-rom.bin\nextrom=roms/aros-ext.bin\ndf0=floppies/Game disk1.adf\n";
    machine.drives[0].image = "floppies/Game disk1.adf";
    await page.start("right");
    await settle();
    await press("Eject");
    assert(machine.text.includes("df0=\n") && machine.text.includes("extrom=roms/aros-ext.bin\n"));
    await press("Settings...");
    const extended = ids.view.all((e) => e.tag === "div" && e.children[0] && e.children[0].textContent === "Extended ROM")[0].all((e) => e.tag === "select")[0];
    assert(extended.value === "roms/aros-ext.bin");
    extended.value = "roms/kick31.rom";
    extended.onchange();
    await press("Apply");
    assert(machine.text.includes("extrom=roms/kick31.rom\n"));
    page.settings().extrom = "";
    await press("OK");
    assert(!machine.text.includes("extrom"));

    /* a drive can be a folder, one of the shared ones too; what an old file says of Shared: goes when it is saved */
    machine.text += "shared=shared\nsharedboot=5\n";
    await press("Settings...");
    await press("Drives");
    const setting = (label) => ids.view.all((e) => e.tag === "div" && e.children[0] && e.children[0].textContent === label)[0];
    assert(!setting("Shared folder") && !setting("Shared access") && !setting("Boot from Shared"));
    const device = setting("Device 0").all((e) => e.tag === "select")[0];
    assert(device.all((e) => e.tag === "option").some((e) => e.value === "/Amiga/shared"));
    const access = () => setting("Device 0 access").all((e) => e.tag === "select")[0];
    page.settings().harddrive = "harddrives/a.vhd";
    await press("Drives");
    assert(access().disabled);
    device.value = "/Amiga/shared";
    device.onchange();
    assert(!access().disabled && setting("Device 1 access").all((e) => e.tag === "select")[0].disabled);
    access().value = "on";
    access().onchange();
    await press("OK");
    assert(machine.text.includes("harddrive=/Amiga/shared\n") && !/^shared/m.test(machine.text) && machine.text.includes("harddrivereadonly=on\n") && !machine.text.includes("harddrive1readonly"));

    const config = page.parseConfig("kickstart=a\r\nfloppyclick=on\nsharedboot=-5\n");
    assert(config.floppyclick === "60" && !("sharedboot" in config));
    const text = page.formatConfig(page.parseConfig(""));
    assert(!text.includes("shared") && !text.includes("cpuspeed") && !text.includes("floppyspeed") && !text.includes("cd=") && text.startsWith("kickstart=\nharddrive=\n"));
    assert(page.formatConfig(page.parseConfig("floppyspeed=4\n")).endsWith("floppyspeed=4\n"));
    assert(page.formatConfig(page.parseConfig("rtgmem=16\n")).endsWith("rtgmem=16\n"));
    assert(page.formatConfig(page.parseConfig("chipmem=512\n")).endsWith("chipmem=512\n"));
    assert(!/chipmem/.test(page.formatConfig(page.parseConfig("chipmem=2048\n"))));
    assert(page.formatConfig(page.parseConfig("z3mem=128\n")).endsWith("z3mem=128\n"));
    assert(!/z3mem/.test(page.formatConfig(page.parseConfig("z3mem=0\n"))));
    assert(!/rtgmem/.test(page.formatConfig(page.parseConfig("rtgmem=8\n"))));
    assert(page.nextDisk("floppies/Game disk2.adf") === "floppies/Game disk1.adf");
    assert(page.nextDisk("floppies/other.adf") === "");

    /* reboot asks first */
    assert(ids.state.all((e) => e.tag === "button").length === 0);
    await press("Machine");
    calls.length = 0;
    window.confirm = () => false;
    await press("Restart A1200");
    assert(calls.length === 0);
    window.confirm = () => true;
    await press("Restart A1200");
    assert(calls[0].method === "PUT" && calls[0].url === "/v1/machine:reboot");

    /* the machine's settings: values go in the body, and a new password is used from then on */
    const save = async (label, value) => {
        const row = ids.view.all((e) => e.tag === "div" && e.children[0] && e.children[0].textContent === label)[0];
        row.all((e) => e.tag === "input")[0].value = value;
        calls.length = 0;
        row.all((e) => e.tag === "button")[0].onclick();
        await settle();
    };
    await save("Name on the network", "amiga");
    assert(calls[0].url === "/v1/settings/hostname" && calls[0].body === "amiga");
    calls.length = 0;
    await press("off");
    assert(calls[0].url === "/v1/settings/ftp" && calls[0].body === "on");
    calls.length = 0;
    await press("Menu");
    assert(calls[0].url === "/v1/machine:menu");
    calls.length = 0;
    assert(buttons("Screenshot").length === 1);
    await press("Exit to trapdoor");
    assert(calls[0].url === "/v1/machine:linux");
    await save("Password", "right");
    assert(calls[0].url === "/v1/settings/password" && calls[0].body === "right");

    /* the drives on the Configs page: a list and an Eject to a drive, and no Floppies page */
    await press("Configs");
    const lists = () => ids.view.all((e) => e.tag === "select");
    assert(lists().length === 2 && buttons("Eject").length === 2);
    assert(buttons("Eject")[0].disabled && !buttons("Eject")[1].disabled);
    /* the disk in DF1 is not offered to DF0 */
    assert(!lists()[0].textContent.includes("Game disk1") && lists()[0].textContent.includes("Game disk2"));
    calls.length = 0;
    lists()[0].value = "floppies/Game disk2.adf";
    lists()[0].onchange();
    await settle();
    assert(calls[0].url === "/v1/drives/df0:mount?image=Game%20disk2.adf");
    calls.length = 0;
    await press("Eject", 1);
    assert(calls[0].url === "/v1/drives/df1:remove");

    /* the disk images: one list, a click marks a disk, and a disk in a drive is left alone */
    await press("Floppies");
    ["New...", "Copy...", "Rename...", "Delete..."].forEach((l) => assert(buttons(l).length === 1, l));
    const rows = () => ids.view.all((e) => e.tag === "tr").slice(1);
    assert(rows().length === 2 && rows()[0].className === "on" && !buttons("Delete...")[0].disabled);
    rows()[1].onclick();
    assert(rows()[1].className === "on" && buttons("Delete...")[0].disabled);
    rows()[0].onclick();
    calls.length = 0;
    await press("Rename...");
    assert(calls[0].url === "/v1/floppies/Game%20disk1.adf:rename?to=Copy");
    calls.length = 0;
    await press("Delete...");
    assert(calls[0].method === "DELETE" && calls[0].url === "/v1/floppies/Game%20disk1.adf");
    calls.length = 0;
    await press("New...");
    assert(calls[0].url === "/v1/floppies/Copy:new");

    /* the hard drives' checkpoints: nothing to press while the Amiga runs */
    machine.hard = [{ name: "hd0", image: "harddrives/Work.vhd", checkpoint: "active", percent: 85, sizeMB: 256,
                      warning: true, busy: false, progress: 0, error: "" }];
    await page.start("right");
    await settle();
    await press("Storage");
    assert(ids.view.textContent.includes("85% of 256 MB used. NEARLY FULL"));
    calls.length = 0;
    await press("New...");
    assert(calls[0].url === "/v1/hardfiles/Copy.vhd:new?size=500&ready=1");
    assert(buttons("Convert to VHD...").length === 1);
    ["Checkpoint...", "Revert...", "Merge..."].forEach((l) => assert(buttons(l)[0].disabled, l + " is on"));
    machine.state = "stopped";
    await page.start("right");
    await settle();
    assert(buttons("Checkpoint...")[0].disabled);
    calls.length = 0;
    window.confirm = () => false;
    await press("Merge...");
    assert(calls.length === 0);
    window.confirm = () => true;
    await press("Revert...");
    assert(calls[0].method === "PUT" && calls[0].url === "/v1/drives/hd0:revert");
    machine.hard[0].checkpoint = "none";
    await page.start("right");
    await settle();
    calls.length = 0;
    await press("Checkpoint...");
    assert(calls[0].url === "/v1/drives/hd0:checkpoint?size=256");

    console.log("page.html's script: ok");
})().catch((e) => { console.error(e); process.exit(1); });
