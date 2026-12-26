/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A read-only directory drive: the folder baremetal/shared on the USB stick appears as the AmigaDOS volume "Shared".
 * The Amiga sees a 64 KB Zorro II board whose diagnostic area (dosdir/dosdir.s) makes the device SH0: and holds its
 * handler. The handler does nothing but hand each packet to this file, in a request block whose address it writes to
 * a register of the board; the packet is answered here, and the handler replies it.
 *
 * Every address that comes from the Amiga is checked before it is used, and the Amiga's memory is read and written a
 * byte at a time, big end first, so the file also builds on a PC (dirtest/). Nothing on the stick is ever written.
 */

#include <stdint.h>

#include "dosdir_h6.h"
#include "dosdir_rom.h"

#ifdef THEA_H6
#include "support.h"
#define say(...)    kprintf(__VA_ARGS__)
#else
#define say(...)    ((void)0)
#endif

#define FOLDER          "baremetal/shared"
#define VOLUME          "Shared"

#define DIAG_AT         0x0100          /* the diagnostic area in the board: er_InitDiagVec below */
#define REG_REQUEST     0x4000          /* as in dosdir.s */

/* the request block, as in dosdir.s */
#define RQ_PACKET       0
#define RQ_SPARE        4               /* memory for one struct FileLock */
#define RQ_VOLUME       8               /* memory for the volume's DosList entry and its name */
#define RQ_PORT         12              /* the handler's message port */
#define RQ_FLAGS        16              /* from here: */
#define RQ_FREE         20              /* memory of a FileLock to give back */
#define RQ_SIZE         24

#define SPARE_USED      1u              /* the spare is a lock now: get another */
#define FREE_LOCK       2u              /* give back rq_Free */
#define MORE            4u              /* the packet is not done: write the register again */

#define LOCK_SIZE       20
#define VOLUME_SIZE     52              /* struct DosList (44) and a BSTR */
#define PACKET_SIZE     48
#define FIB_SIZE        260
#define INFO_SIZE       36
#define HANDLE_SIZE     44              /* struct FileHandle */

#ifndef CHUNK
#define CHUNK           0x8000          /* most bytes of a file read before the Amiga gets a turn */
#endif
#define NAME_MOST       106             /* longest name a FileInfoBlock passes on; longer ones are not shown */
#define PATH_MOST       512             /* below the folder */
#define OBJECTS         384             /* locks and open files at once; the first stands for lock 0, the root */

/* packets */
enum {
    ACTION_STARTUP = 0, ACTION_DIE = 5, ACTION_CURRENT_VOLUME = 7, ACTION_LOCATE_OBJECT = 8, ACTION_RENAME_DISK = 9,
    ACTION_FREE_LOCK = 15, ACTION_DELETE_OBJECT = 16, ACTION_RENAME_OBJECT = 17, ACTION_MORE_CACHE = 18,
    ACTION_COPY_DIR = 19, ACTION_SET_PROTECT = 21, ACTION_CREATE_DIR = 22, ACTION_EXAMINE_OBJECT = 23,
    ACTION_EXAMINE_NEXT = 24, ACTION_DISK_INFO = 25, ACTION_INFO = 26, ACTION_FLUSH = 27, ACTION_SET_COMMENT = 28,
    ACTION_PARENT = 29, ACTION_INHIBIT = 31, ACTION_SET_DATE = 34, ACTION_SAME_LOCK = 40, ACTION_READ = 'R',
    ACTION_WRITE = 'W', ACTION_FINDUPDATE = 1004, ACTION_FINDINPUT = 1005, ACTION_FINDOUTPUT = 1006,
    ACTION_END = 1007, ACTION_SEEK = 1008, ACTION_MAKE_LINK = 1021, ACTION_SET_FILE_SIZE = 1022,
    ACTION_FH_FROM_LOCK = 1026, ACTION_IS_FILESYSTEM = 1027, ACTION_CHANGE_MODE = 1028, ACTION_COPY_DIR_FH = 1030,
    ACTION_PARENT_FH = 1031, ACTION_EXAMINE_FH = 1034, ACTION_SET_OWNER = 1036
};

/* errors */
enum {
    NO_FREE_STORE = 103, OBJECT_IN_USE = 202, OBJECT_NOT_FOUND = 205, ACTION_NOT_KNOWN = 209,
    INVALID_COMPONENT_NAME = 210, INVALID_LOCK = 211, OBJECT_WRONG_TYPE = 212, NOT_VALIDATED = 213,
    WRITE_PROTECTED = 214, NOT_MOUNTED = 218, SEEK_ERROR = 219, NO_MORE_ENTRIES = 232
};

#define DOSTRUE         0xffffffffu
#define ID_DOS_DISK     0x444f5300u

/* autoconfig, as board_nibbles in start_h6.c; all but the first two are upside down */
const uint8_t h6_dosdir_nibbles[0x30] = {
    /* 00 */ 0xd, 0x1,                             /* Zorro II, with a diagnostic area; 64 KB */
    /* 04 */ 0xe, 0xd,                             /* product 0x12 */
    /* 08 */ 0xf, 0xf, 0xf, 0xf,                   /* not memory */
    /* 10 */ 0x9, 0x2, 0x8, 0xc,                   /* manufacturer 0x6d73 */
    /* 18 */ 0xe, 0x1, 0xf, 0x5, 0x1, 0x4, 0x9, 0x5,
    /* 28 */ 0xf, 0xe, 0xf, 0xf,                   /* er_InitDiagVec 0x0100 */
    /* 30 */ 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf,
};

enum { FREE, LOCK, OPEN };

typedef struct {
    uint8_t kind, listing;
    uint16_t generation;
    uint32_t lock;                  /* a lock: the Amiga address of its FileLock */
    uint32_t position;              /* an open file */
    share_entry_t entry;
    char path[PATH_MOST];           /* below the folder, as on the stick: "" is the folder itself */
    share_dir_t dir;                /* a listing under way, when listing: */
    uint32_t dir_index;             /* how many names it has given */
} object_t;

static object_t object[OBJECTS];
static share_raw_t stick;
static share_entry_t folder;
static char folder_path[PATH_MOST] = FOLDER;
static int present, started;
static uint32_t base;
static uint32_t pending, pending_done;      /* a read in pieces: its packet, and how far it is */
static uint32_t port, volume;

static uintptr_t memory_zero;
static uint32_t memory_top = 0xa00000;

/* ---- the Amiga's memory ---------------------------------------------------------------------------------------- */

void h6_dosdir_memory(uintptr_t zero, uint32_t top)
{
    memory_zero = zero;
    memory_top = top;
}

/* length bytes at an Amiga address, or 0 if they are not all in its memory above the vectors */
static uint8_t *guest(uint32_t address, uint32_t length)
{
    if (address < 0x400 || address >= memory_top || length > memory_top - address)
        return 0;
    return (uint8_t *)(memory_zero + address);
}

/* a BPTR as an address; 0 for one that cannot be */
static uint32_t baddr(uint32_t b)
{
    return b < 0x40000000u ? b << 2 : 0;
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void zero(void *p, uint32_t n)
{
    uint8_t *b = p;
    while (n--)
        *b++ = 0;
}

static void copy(void *to, const void *from, uint32_t n)
{
    uint8_t *t = to;
    const uint8_t *f = from;
    while (n--)
        *t++ = *f++;
}

static uint32_t length_of(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

/* a BSTR as a C string: 1, or 0 if it is not in memory */
static int bstr(uint32_t b, char *out /* 256 */)
{
    uint32_t a = baddr(b);
    const uint8_t *p = guest(a, 1);
    if (!p || !guest(a, 1u + p[0]))
        return 0;
    copy(out, p + 1, p[0]);
    out[p[0]] = 0;
    return 1;
}

static void put_bstr(uint8_t *to, const char *s)
{
    uint32_t n = length_of(s);
    to[0] = (uint8_t)n;
    copy(to + 1, s, n);
    to[1 + n] = 0;
}

/* ---- the folder ------------------------------------------------------------------------------------------------ */

static int shown(const share_entry_t *e)
{
    return !e->hidden && length_of(e->name) <= NAME_MOST && e->size <= 0x7fffffff;
}

/* the entry a path below the folder names: 0, or an error */
static uint32_t find(const char *path, share_entry_t *out)
{
    if (!*path) {
        copy(out, &folder, sizeof *out);
        return 0;
    }
    return share_lookup(&folder, path, out) == 1 ? 0 : OBJECT_NOT_FOUND;
}

/* take the last part off a path; 0 if there is none */
static int up(char *path)
{
    uint32_t n = length_of(path);
    if (!n)
        return 0;
    while (n && path[n - 1] != '/')
        n--;
    path[n ? n - 1 : 0] = 0;
    return 1;
}

/*
 * Follow an AmigaDOS name from the directory in path and entry, which end up as what it names: 0, or an error.
 * "device:" starts at the root; a '/' with no name before it goes up.
 */
static uint32_t follow(const char *name, char *path, share_entry_t *entry)
{
    for (const char *p = name; *p; p++)
        if (*p == ':') {
            path[0] = 0;
            copy(entry, &folder, sizeof *entry);
            name = p + 1;
        }

    while (*name) {
        if (*name == '/') {
            if (!up(path))
                return OBJECT_NOT_FOUND;
            uint32_t error = find(path, entry);
            if (error)
                return error;
            name++;
            continue;
        }

        char part[NAME_MOST + 1];
        uint32_t n = 0;
        while (name[n] && name[n] != '/') {
            if (n == NAME_MOST)
                return INVALID_COMPONENT_NAME;
            part[n] = name[n];
            n++;
        }
        part[n] = 0;
        if (!entry->directory)
            return OBJECT_WRONG_TYPE;

        share_entry_t next;
        if (share_lookup(entry, part, &next) != 1 || !shown(&next))
            return OBJECT_NOT_FOUND;

        uint32_t at = length_of(path), more = length_of(next.name);
        if (at + more + 2 > PATH_MOST)
            return INVALID_COMPONENT_NAME;
        if (at)
            path[at++] = '/';
        copy(path + at, next.name, more + 1);
        copy(entry, &next, sizeof *entry);
        name += n;
        if (*name == '/')
            name++;
    }
    return 0;
}

/* ---- locks and open files -------------------------------------------------------------------------------------- */

static uint32_t key_of(const object_t *o)
{
    return (uint32_t)o->generation << 16 | (uint32_t)(o - object);
}

static object_t *keyed(uint32_t key, int kind)
{
    uint32_t i = key & 0xffff;
    if (!i || i >= OBJECTS || object[i].kind != kind || object[i].generation != key >> 16)
        return 0;
    return &object[i];
}

/* the object of a lock, the first for lock 0; 0 for what is no lock of ours */
static object_t *locked(uint32_t b)
{
    if (!b)
        return &object[0];
    uint32_t a = baddr(b);
    const uint8_t *l = guest(a, LOCK_SIZE);
    if (!l)
        return 0;
    object_t *o = keyed(get32(l + 4), LOCK);
    return o && o->lock == a ? o : 0;
}

static void release(object_t *o)
{
    o->kind = FREE;
    o->listing = 0;
    o->lock = 0;
}

static object_t *allocate(int kind, const char *path, const share_entry_t *entry)
{
    for (int i = 1; i < OBJECTS; i++) {
        object_t *o = &object[i];
        if (o->kind != FREE)
            continue;
        o->kind = (uint8_t)kind;
        if (!++o->generation)
            o->generation = 1;
        o->listing = 0;
        o->lock = 0;
        o->position = 0;
        copy(&o->entry, entry, sizeof o->entry);
        copy(o->path, path, length_of(path) + 1);
        return o;
    }
    return 0;
}

/* make the spare a lock; res1 is its BPTR. 0, or an error */
static uint32_t make_lock(uint8_t *request, const char *path, const share_entry_t *entry, uint32_t access,
                          uint32_t *res1)
{
    uint32_t a = get32(request + RQ_SPARE);
    uint8_t *l = guest(a, LOCK_SIZE);

    if (!l || (a & 3) || (get32(request + RQ_FLAGS) & SPARE_USED))
        return NO_FREE_STORE;
    /* memory that is a spare again cannot still be a lock */
    for (int i = 1; i < OBJECTS; i++)
        if (object[i].kind == LOCK && object[i].lock == a)
            release(&object[i]);
    object_t *o = allocate(LOCK, path, entry);
    if (!o)
        return NO_FREE_STORE;
    o->lock = a;
    put32(l + 0, 0);                        /* fl_Link */
    put32(l + 4, key_of(o));                /* fl_Key */
    put32(l + 8, access);                   /* fl_Access */
    put32(l + 12, port);                    /* fl_Task */
    put32(l + 16, volume >> 2);             /* fl_Volume */
    put32(request + RQ_FLAGS, get32(request + RQ_FLAGS) | SPARE_USED);
    *res1 = a >> 2;
    return 0;
}

/* ---- what the packets ask -------------------------------------------------------------------------------------- */

/* fill a FileInfoBlock: 0, or an error */
static uint32_t examine(uint32_t b, const share_entry_t *e, int root, uint32_t key)
{
    uint8_t *f = guest(baddr(b), FIB_SIZE);
    if (!f)
        return OBJECT_WRONG_TYPE;
    uint32_t type = root ? 1u : e->directory ? 2u : (uint32_t)-3;
    uint32_t size = (uint32_t)e->size;

    zero(f, FIB_SIZE);
    put32(f + 0, key);                      /* fib_DiskKey */
    put32(f + 4, type);                     /* fib_DirEntryType */
    put_bstr(f + 8, root ? VOLUME : e->name);
    put32(f + 120, type);                   /* fib_EntryType */
    put32(f + 124, size);
    put32(f + 128, (size + 511) / 512);     /* fib_NumBlocks */
    put32(f + 132, e->days);
    put32(f + 136, e->mins);
    put32(f + 140, e->ticks);
    return 0;
}

/* the next name of a directory; fib_DiskKey says how many it has had */
static uint32_t examine_next(object_t *o, const share_entry_t *dir, uint32_t b)
{
    uint8_t *f = guest(baddr(b), FIB_SIZE);
    if (!f || !dir->directory)
        return OBJECT_WRONG_TYPE;

    uint32_t index = get32(f);
    share_entry_t e;
    int r;

    if (!o->listing || o->dir_index != index) {
        o->listing = 0;
        if (share_dir_open(dir, &o->dir))
            return NOT_VALIDATED;
        for (uint32_t i = 0; i < index;) {
            r = share_dir_next(&o->dir, &e);
            if (r != 1)
                return r ? NOT_VALIDATED : NO_MORE_ENTRIES;
            i += shown(&e);
        }
        o->listing = 1;
        o->dir_index = index;
    }
    do
        r = share_dir_next(&o->dir, &e);
    while (r == 1 && !shown(&e));
    if (r != 1) {
        o->listing = 0;
        return r ? NOT_VALIDATED : NO_MORE_ENTRIES;
    }
    o->dir_index = index + 1;
    return examine(b, &e, 0, index + 1);
}

static uint32_t disk_info(uint32_t b)
{
    uint8_t *d = guest(baddr(b), INFO_SIZE);
    if (!d)
        return OBJECT_WRONG_TYPE;
    int busy = 0;
    for (int i = 1; i < OBJECTS; i++)
        busy |= object[i].kind != FREE;

    zero(d, INFO_SIZE);
    put32(d + 8, 80);                       /* id_DiskState: write protected */
    put32(d + 12, 0x10000);                 /* id_NumBlocks: full, as a disk that takes nothing more is */
    put32(d + 16, 0x10000);                 /* id_NumBlocksUsed */
    put32(d + 20, 512);
    put32(d + 24, ID_DOS_DISK);
    put32(d + 28, volume >> 2);
    put32(d + 32, busy ? DOSTRUE : 0);
    return 0;
}

static uint32_t startup(uint8_t *request, uint32_t node_b)
{
    uint32_t p = get32(request + RQ_PORT), v = get32(request + RQ_VOLUME);
    uint8_t *node = guest(baddr(node_b), 44), *entry = guest(v, VOLUME_SIZE);

    if (!present)
        return OBJECT_NOT_FOUND;
    if (!node || !entry || (v & 3) || !guest(p, 1))
        return NO_FREE_STORE;
    port = p;
    volume = v;
    zero(entry, VOLUME_SIZE);
    put32(entry + 4, 2);                    /* dol_Type: DLT_VOLUME */
    put32(entry + 8, port);                 /* dol_Task */
    put32(entry + 32, ID_DOS_DISK);         /* dol_DiskType */
    put32(entry + 40, (volume + 44) >> 2);  /* dol_Name */
    put_bstr(entry + 44, VOLUME);
    put32(node + 8, port);                  /* dn_Task: packets for SH0: come to the handler */
    started = 1;
    say("[H6] the stick's %s is the volume " VOLUME ":\n", folder_path);
    return 0;
}

static uint32_t open_file(uint32_t handle_b, uint32_t lock_b, uint32_t name_b)
{
    uint8_t *handle = guest(baddr(handle_b), HANDLE_SIZE);
    object_t *dir = locked(lock_b);
    char name[256], path[PATH_MOST];
    share_entry_t e;

    if (!handle)
        return OBJECT_WRONG_TYPE;
    if (!dir)
        return INVALID_LOCK;
    if (!bstr(name_b, name))
        return INVALID_COMPONENT_NAME;
    copy(path, dir->path, length_of(dir->path) + 1);
    copy(&e, &dir->entry, sizeof e);
    uint32_t error = follow(name, path, &e);
    if (error)
        return error;
    if (e.directory)
        return OBJECT_WRONG_TYPE;
    object_t *o = allocate(OPEN, path, &e);
    if (!o)
        return NO_FREE_STORE;
    put32(handle + 36, key_of(o));          /* fh_Arg1 */
    return 0;
}

/* one piece of a read. MORE in the request if there is another to come */
static uint32_t read_file(uint8_t *request, uint32_t packet, object_t *o, uint32_t buffer, uint32_t wanted,
                          uint32_t *res1)
{
    uint32_t done = pending == packet ? pending_done : 0;
    pending = 0;

    if (wanted > 0x7fffffff)
        return SEEK_ERROR;
    uint32_t left = o->position < o->entry.size ? (uint32_t)o->entry.size - o->position : 0;
    uint32_t total = wanted < left ? wanted : left;
    if (done > total)
        done = 0;
    uint32_t n = total - done < CHUNK ? total - done : CHUNK;

    if (n) {
        uint8_t *to = guest(buffer, total);
        if (!to)
            return SEEK_ERROR;
        if (share_read(&o->entry, (uint64_t)o->position + done, to + done, n) != (int32_t)n)
            return NOT_VALIDATED;
        done += n;
    }
    if (done < total) {
        pending = packet;
        pending_done = done;
        put32(request + RQ_FLAGS, MORE);
    } else {
        o->position += total;
        *res1 = total;
    }
    return 0;
}

/* answer a packet: res1 and res2 are set here */
static void answer(uint8_t *request, uint32_t packet, uint8_t *p)
{
    uint32_t type = get32(p + 8), arg[4];
    for (int i = 0; i < 4; i++)
        arg[i] = get32(p + 20 + 4 * i);

    uint32_t res1 = DOSTRUE, error = 0, failed = 0;     /* failed: res1 when there is an error */
    object_t *o;
    char name[256], path[PATH_MOST];
    share_entry_t e;

    if (!started && type != ACTION_STARTUP) {
        error = NOT_MOUNTED;
    } else switch (type) {
    case ACTION_STARTUP:
        if (!started)
            error = startup(request, arg[2]);
        break;

    case ACTION_IS_FILESYSTEM:
    case ACTION_FLUSH:
    case ACTION_INHIBIT:
    case ACTION_MORE_CACHE:
    case ACTION_CHANGE_MODE:
        break;

    case ACTION_DIE:
        error = OBJECT_IN_USE;
        break;

    case ACTION_CURRENT_VOLUME:
        res1 = volume >> 2;
        break;

    case ACTION_LOCATE_OBJECT:
        o = locked(arg[0]);
        if (!o) {
            error = INVALID_LOCK;
        } else if (!bstr(arg[1], name)) {
            error = INVALID_COMPONENT_NAME;
        } else {
            copy(path, o->path, length_of(o->path) + 1);
            copy(&e, &o->entry, sizeof e);
            error = follow(name, path, &e);
            if (!error)
                error = make_lock(request, path, &e, arg[2], &res1);
        }
        break;

    case ACTION_COPY_DIR:
        o = locked(arg[0]);
        if (!o)
            error = INVALID_LOCK;
        else
            error = make_lock(request, o->path, &o->entry, (uint32_t)-2, &res1);
        break;

    case ACTION_COPY_DIR_FH:
        o = keyed(arg[0], OPEN);
        if (!o)
            error = INVALID_LOCK;
        else
            error = make_lock(request, o->path, &o->entry, (uint32_t)-2, &res1);
        break;

    case ACTION_PARENT:
    case ACTION_PARENT_FH:
        o = type == ACTION_PARENT ? locked(arg[0]) : keyed(arg[0], OPEN);
        if (!o) {
            error = INVALID_LOCK;
        } else {
            copy(path, o->path, length_of(o->path) + 1);
            if (!up(path)) {
                res1 = 0;                               /* the root has no parent, and that is no error */
            } else {
                error = find(path, &e);
                if (!error)
                    error = make_lock(request, path, &e, (uint32_t)-2, &res1);
            }
        }
        break;

    case ACTION_FREE_LOCK:
        if (arg[0]) {
            o = locked(arg[0]);
            if (!o) {
                error = INVALID_LOCK;
            } else {
                put32(request + RQ_FREE, o->lock);
                put32(request + RQ_FLAGS, FREE_LOCK);
                release(o);
            }
        }
        break;

    case ACTION_SAME_LOCK: {
        object_t *a = locked(arg[0]), *b = locked(arg[1]);
        if (!a || !b)
            error = INVALID_LOCK;
        else if (a->entry.cluster != b->entry.cluster || a->entry.directory != b->entry.directory ||
                 length_of(a->path) != length_of(b->path))
            res1 = 0;
        else
            for (uint32_t i = 0; a->path[i]; i++)
                if (a->path[i] != b->path[i])
                    res1 = 0;
        break;
    }

    case ACTION_EXAMINE_OBJECT:
        o = locked(arg[0]);
        if (!o)
            error = INVALID_LOCK;
        else
            error = examine(arg[1], &o->entry, !o->path[0], 0);
        break;

    case ACTION_EXAMINE_FH:
        o = keyed(arg[0], OPEN);
        if (!o)
            error = INVALID_LOCK;
        else
            error = examine(arg[1], &o->entry, 0, 0);
        break;

    case ACTION_EXAMINE_NEXT:
        o = locked(arg[0]);
        if (!o)
            error = INVALID_LOCK;
        else
            error = examine_next(o, &o->entry, arg[1]);
        break;

    case ACTION_DISK_INFO:
        error = disk_info(arg[0]);
        break;

    case ACTION_INFO:
        error = locked(arg[0]) ? disk_info(arg[1]) : INVALID_LOCK;
        break;

    case ACTION_FINDINPUT:
        error = open_file(arg[0], arg[1], arg[2]);
        break;

    case ACTION_FH_FROM_LOCK: {
        uint8_t *handle = guest(baddr(arg[0]), HANDLE_SIZE);
        o = arg[1] ? locked(arg[1]) : 0;
        if (!handle || !o) {
            error = INVALID_LOCK;
        } else if (o->entry.directory) {
            error = OBJECT_WRONG_TYPE;
        } else {                                        /* the lock becomes the open file */
            put32(request + RQ_FREE, o->lock);
            put32(request + RQ_FLAGS, FREE_LOCK);
            o->kind = OPEN;
            o->lock = 0;
            o->position = 0;
            put32(handle + 36, key_of(o));
        }
        break;
    }

    case ACTION_READ:
        failed = DOSTRUE;                               /* -1 */
        o = keyed(arg[0], OPEN);
        if (!o)
            error = INVALID_LOCK;
        else
            error = read_file(request, packet, o, arg[1], arg[2], &res1);
        break;

    case ACTION_SEEK: {
        failed = DOSTRUE;
        o = keyed(arg[0], OPEN);
        if (!o) {
            error = INVALID_LOCK;
            break;
        }
        int64_t from = arg[2] == DOSTRUE ? 0 :                              /* OFFSET_BEGINNING */
                       arg[2] == 0 ? (int64_t)o->position :                 /* OFFSET_CURRENT */
                       arg[2] == 1 ? (int64_t)o->entry.size : -1;           /* OFFSET_END */
        int64_t to = from + (int32_t)arg[1];
        if (from < 0 || to < 0 || to > (int64_t)o->entry.size) {
            error = SEEK_ERROR;
        } else {
            res1 = o->position;
            o->position = (uint32_t)to;
        }
        break;
    }

    case ACTION_END:
        o = keyed(arg[0], OPEN);
        if (!o)
            error = INVALID_LOCK;
        else
            release(o);
        break;

    case ACTION_WRITE:
    case ACTION_SET_FILE_SIZE:
        failed = DOSTRUE;
        error = WRITE_PROTECTED;
        break;

    case ACTION_RENAME_DISK:
    case ACTION_DELETE_OBJECT:
    case ACTION_RENAME_OBJECT:
    case ACTION_SET_PROTECT:
    case ACTION_CREATE_DIR:
    case ACTION_SET_COMMENT:
    case ACTION_SET_DATE:
    case ACTION_FINDUPDATE:
    case ACTION_FINDOUTPUT:
    case ACTION_MAKE_LINK:
    case ACTION_SET_OWNER:
        error = WRITE_PROTECTED;
        break;

    default:
        error = ACTION_NOT_KNOWN;
        break;
    }

    if (get32(request + RQ_FLAGS) & MORE)
        return;
    put32(p + 12, error ? failed : res1);
    put32(p + 16, error);
}

static void request_at(uint32_t address)
{
    uint8_t *request = guest(address, RQ_SIZE);
    if (!request)
        return;
    put32(request + RQ_FLAGS, 0);
    put32(request + RQ_FREE, 0);
    uint32_t packet = get32(request + RQ_PACKET);
    uint8_t *p = guest(packet, PACKET_SIZE);
    if (p)
        answer(request, packet, p);
}

/* ---- the board ------------------------------------------------------------------------------------------------- */

static void look(void)
{
    for (int i = 0; i < OBJECTS; i++)
        release(&object[i]);
    started = 0;
    pending = port = volume = 0;
    present = stick && folder_path[0] && !share_open(stick) && share_lookup(0, folder_path, &folder) == 1 &&
              folder.directory;

    if (present) {
        object[0].kind = LOCK;
        object[0].path[0] = 0;
        copy(&object[0].entry, &folder, sizeof folder);
    }
}

void h6_dosdir_folder(const char *path)
{
    uint32_t n = length_of(path);
    if (n >= PATH_MOST)
        n = 0;
    copy(folder_path, path, n);
    folder_path[n] = 0;
}

int h6_dosdir_init(share_raw_t raw)
{
    stick = raw;
    base = 0;
    look();
    return present;
}

void h6_dosdir_reset(void)
{
    base = 0;
    look();
}

int h6_dosdir_present(void)
{
    return present;
}

void h6_dosdir_placed(uint32_t address)
{
    base = address;
    say("[H6] directory drive at 0x%08x\n", address);
}

int h6_dosdir_address(uint64_t far)
{
    return base && far >= base && far < (uint64_t)base + 0x10000u;
}

uint64_t h6_dosdir_read(uint64_t far, int size)
{
    uint64_t v = 0;

    for (int i = 0; i < size && i < 8; i++) {
        uint32_t at = (uint32_t)(far + i) - base - DIAG_AT;
        v = v << 8 | (at < sizeof dosdir_rom ? dosdir_rom[at] : 0);
    }
    return v;
}

void h6_dosdir_write(uint64_t far, uint64_t value, int size)
{
    static uint32_t high;
    uint32_t reg = (uint32_t)far - base;

    if (reg == REG_REQUEST && size == 4) {
        request_at((uint32_t)value);
    } else if (reg == REG_REQUEST && size == 2) {   /* a long as two words */
        high = (uint32_t)value << 16;
    } else if (reg == REG_REQUEST + 2 && size == 2) {
        request_at(high | (uint32_t)(value & 0xffff));
    }
}
