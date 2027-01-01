/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A directory drive: the folder baremetal/shared on the USB stick appears as the AmigaDOS volume "Shared".
 * The Amiga sees a 64 KB Zorro II board whose diagnostic area (dosdir/dosdir.s) makes the device SH0: and holds its
 * handler. The handler does nothing but hand each packet to this file, in a request block whose address it writes to
 * a register of the board; the packet is answered here, and the handler replies it.
 *
 * Every address that comes from the Amiga is checked before it is used, and the Amiga's memory is read and written a
 * byte at a time, big end first, so the file also builds on a PC (dirtest/).
 *
 * The stick is read through share_h6.c. It is written only through the h6_store_t given to h6_dosdir_store(); without
 * one the volume is read-only. After every change the volume is opened afresh, and each lock and open file looks itself
 * up again by its path when next used.
 *
 * One more volume is CD0:, a CD image that iso_h6.c reads: read-only, and its disc can be changed while the Amiga runs
 * (h6_dosdir_cd_change()). The board has a register that changes with the disc. The handler looks at it once a second,
 * takes the old volume off DOS's list, asks here (REG_DISC) for the new one, and tells Workbench. Until it has asked, the
 * drive is empty; what the Amiga still holds of an earlier disc only gives errors and can be given back.
 */

#include <stdint.h>

#include "dosdir_h6.h"
#include "dosdir_rom.h"
#include "iso_h6.h"
#include "queue_h6.h"

#ifdef THEA_H6
#include "support.h"
#define say(...)    kprintf(__VA_ARGS__)
#else
#define say(...)    ((void)0)
#endif

#define FOLDER          "baremetal/shared"
#define SHARED_NAME     "Shared"
#define VOLUMES         H6_DOSDIR_VOLUMES       /* Shared:, the folders that are Device 0 and 1, CD0: */
#define CD              3
#define LABEL_MOST      30      /* of a volume's name */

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
#define VOLUME_FREE     8u              /* REG_DISC: nothing is held of the old volume, its memory can go */
#define DISC_IN         16u             /* REG_DISC: there is a disc, rq_Volume is filled in */

#define LOCK_SIZE       20
#define VOLUME_SIZE     76              /* struct DosList (44) and a BSTR of LABEL_MOST, and its 0 */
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
#define KEPT            8               /* files that h6_dosdir_keep() holds */
#define REG_BOOT        0x4004          /* a byte a volume, read: the boot priority, -128 for none (as in dosdir.s) */
#define REG_HERE        0x4008          /* a byte a volume, read: 1 if it is there */
#define REG_CHANGED     0x400c          /* a byte, read: another after each change of CD0:'s disc */
#define REG_DISC        0x4010          /* the request block of CD0:'s handler, written: what is in the drive now? */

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
    WRITE_PROTECTED = 214, NOT_MOUNTED = 218, SEEK_ERROR = 219, DELETE_PROTECTED = 222, FILE_PROTECTED = 223,
    NO_DISK = 226, NO_MORE_ENTRIES = 232, OBJECT_EXISTS = 203, TOO_BIG = 221
};

#define EXCLUSIVE       0xffffffffu     /* ACCESS_WRITE; anything else is shared */
#define SHARED          0xfffffffeu

#define DOSTRUE         0xffffffffu
#define ID_DOS_DISK     0x444f5300u
#define ID_NO_DISK      0xffffffffu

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
    uint8_t kind, listing, exclusive, written;
    uint8_t metas;                  /* listing: the folder has side files */
    uint16_t generation;
    uint32_t seen;                  /* the volume's epoch the entry was read in */
    uint32_t lock;                  /* a lock: the Amiga address of its FileLock */
    uint32_t position;              /* an open file */
    share_entry_t entry;
    char path[PATH_MOST];           /* below the folder, as on the stick: "" is the folder itself */
    share_dir_t dir;                /* a listing under way, when listing: */
    uint32_t dir_index;             /* the folder's entry it has got to */
} object_t;

/* what is the volume's own: each has its handler, and V is the one whose packet is being answered */
typedef struct {
    object_t object_[OBJECTS];
    share_entry_t folder_;
    char folder_path_[PATH_MOST];
    char name[LABEL_MOST + 1];
    int present_, started_;
    uint32_t pending_, pending_done_;         /* a read in pieces: its packet, and how far it is */
    uint32_t queued_;                         /* this packet's answer has writes waiting in queue_h6.c */
    int queued_more_;                         /* and more to do after them */
    uint32_t losses_;                         /* h6_queue_losses() before them */
    uint32_t port_, volume_;
    uint32_t request;                       /* where its handler's request block is */
    int boot_priority;                      /* -128: not booted from */
    int read_only;                          /* the configuration's wish, though the stick could be written */
    /* CD0: only. present: there is a drive */
    int disc_in;                            /* iso_h6.c has folder_path's image open */
    int disc_new;                           /* and the handler has not asked for it yet */
    uint32_t disc;                          /* goes up with each change; an object's seen is the disc it is of */
    share_entry_t disc_file;
} volume_t;

static volume_t volumes[VOLUMES] = {
    { .folder_path_ = FOLDER, .name = SHARED_NAME, .boot_priority = -128 },
    [CD] = { .read_only = 1, .boot_priority = -128 }
};
static volume_t *V = &volumes[0];

#define object          (V->object_)
#define folder          (V->folder_)
#define folder_path     (V->folder_path_)
#define present         (V->present_)
#define started         (V->started_)
#define pending         (V->pending_)
#define pending_done    (V->pending_done_)
#define port            (V->port_)
#define volume          (V->volume_)

static share_raw_t stick;
static uint32_t base;
static uint32_t epoch;                      /* goes up with every change to the stick */
static const h6_store_t *store;
static char kept[KEPT][PATH_MOST];
static int keeping, keep_all;

/* may the Amiga change what is on this volume? */
static int writable(void)
{
    return store && !V->read_only;
}

static int is_cd(void)
{
    return V == &volumes[CD];
}

/* the files are the stick's or the disc's */
static int lookup(const share_entry_t *from, const char *path, share_entry_t *out)
{
    return is_cd() ? h6_iso_lookup(from, path, out) : share_lookup(from, path, out);
}

static int dir_open(const share_entry_t *dir, share_dir_t *at)
{
    return is_cd() ? h6_iso_dir_open(dir, at) : share_dir_open(dir, at);
}

static int dir_next(share_dir_t *at, share_entry_t *out)
{
    return is_cd() ? h6_iso_dir_next(at, out) : share_dir_next(at, out);
}

static int32_t read_at(const share_entry_t *file, uint64_t offset, void *data, uint32_t count)
{
    return is_cd() ? h6_iso_read(file, offset, data, count) : share_read(file, offset, data, count);
}

/* what an object's seen is when it is up to date */
static uint32_t now(void)
{
    return is_cd() ? V->disc : epoch;
}

static uintptr_t memory_zero;
static uint32_t memory_top = 0xa00000;

/* ---- the Amiga's memory ---------------------------------------------------------------------------------------- */

void h6_dosdir_memory(uintptr_t zero, uint32_t top)
{
    memory_zero = zero;
    memory_top = top;
}

static uintptr_t fast32;
static uint32_t fast32_at, fast32_size;

void h6_dosdir_fast32(uintptr_t memory, uint32_t address, uint32_t length)
{
    fast32 = memory;
    fast32_at = address;
    fast32_size = length;
}

/* length bytes at an Amiga address, or 0 if they are not all in its memory above the vectors */
static uint8_t *guest(uint32_t address, uint32_t length)
{
    if (address >= fast32_at && address - fast32_at < fast32_size)
        return length <= fast32_size - (address - fast32_at) ? (uint8_t *)(fast32 + (address - fast32_at)) : 0;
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

/*
 * The stick keeps only read-only and archive of what AmigaDOS keeps for a file. The other flags and the comment are in a
 * small file beside it, NAME.uaem, as FS-UAE writes them; there is none where the stick's own attributes say it all. The
 * Amiga does not see those files
 */
static uint32_t fold(uint8_t c);

#define META            ".uaem"
#define META_MOST       128
#define COMMENT_MOST    79
#define COMMENT_TOO_BIG 220

static int is_meta(const char *name)
{
    uint32_t n = length_of(name);
    if (n <= sizeof META - 1)
        return 0;
    name += n - (sizeof META - 1);
    for (int i = 0; META[i]; i++)
        if (fold((uint8_t)name[i]) != fold((uint8_t)META[i]))
            return 0;
    return 1;
}

/* where the app's folder and trapdoor's settings are on the stick: 0 not known */
static uint32_t own, settings;

/* these hold the network's passwords, and the program: a volume they are in does not show them */
static int shown(const share_entry_t *e)
{
    if (is_cd())
        return length_of(e->name) <= NAME_MOST && e->size <= 0x7fffffff;
    if (e->directory && e->cluster && (e->cluster == own || e->cluster == settings))
        return 0;
    return !e->hidden && !is_meta(e->name) && length_of(e->name) <= NAME_MOST && e->size <= 0x7fffffff;
}

static uint32_t fold(uint8_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7))
        return c + 32u;
    return c;
}

/* is path a, ignoring case, b or a folder that b is in? */
static int holds(const char *a, const char *b)
{
    while (*a && fold((uint8_t)*a) == fold((uint8_t)*b))
        a++, b++;
    return !*a && (!*b || *b == '/');
}

static int same_name(const char *a, const char *b)
{
    return length_of(a) == length_of(b) && holds(a, b);
}

/* the entry a path below the folder names: 0, or an error */
static uint32_t find(const char *path, share_entry_t *out)
{
    if (!*path) {
        copy(out, &folder, sizeof *out);
        return 0;
    }
    return lookup(&folder, path, out) == 1 ? 0 : OBJECT_NOT_FOUND;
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
 * A name with "device:" or an assign's "C:" comes with the lock it stands for, so it is followed from there; a name
 * that begins with ':' is from the volume's root. A '/' with no name before it goes up.
 */
static uint32_t follow(const char *name, char *path, share_entry_t *entry)
{
    if (*name == ':') {
        path[0] = 0;
        copy(entry, &folder, sizeof *entry);
    }
    for (const char *p = name; *p; p++)
        if (*p == ':')
            name = p + 1;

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

        char part[NAME_MOST + 2];
        uint32_t n = 0;
        part[0] = '/';                          /* so that "baremetal" is only a name here (share_set_home) */
        while (name[n] && name[n] != '/') {
            if (n == NAME_MOST)
                return INVALID_COMPONENT_NAME;
            part[n + 1] = name[n];
            n++;
        }
        part[n + 1] = 0;
        if (!entry->directory)
            return OBJECT_WRONG_TYPE;

        share_entry_t next;
        if (lookup(entry, part, &next) != 1 || !shown(&next))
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
        o->exclusive = o->written = 0;
        o->seen = now();
        copy(&o->entry, entry, sizeof o->entry);
        copy(o->path, path, length_of(path) + 1);
        return o;
    }
    return 0;
}

/* the entry as the stick has it now: 0, or an error */
static uint32_t refresh(object_t *o)
{
    if (is_cd())                                /* a disc does not change, but it can be another one */
        return !V->disc_in || V->disc_new ? NO_DISK : o->seen == V->disc ? 0 : NOT_MOUNTED;
    if (o->seen == epoch)
        return 0;
    o->listing = 0;
    uint32_t error = find(o->path, &o->entry);
    if (!error)
        o->seen = epoch;
    return error;
}

/* is there a lock or an open file on path (exclusive: only an exclusive one), other than `but`? */
static int in_use(const char *path, int exclusive, const object_t *but)
{
    for (int i = 1; i < OBJECTS; i++)
        if (&object[i] != but && object[i].kind != FREE && (!exclusive || object[i].exclusive) &&
            (!is_cd() || object[i].seen == V->disc) &&
            same_name(object[i].path, path))
            return 1;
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
    if (in_use(path, access != EXCLUSIVE, 0))
        return OBJECT_IN_USE;
    /* memory that is a spare again cannot still be a lock */
    for (int i = 1; i < OBJECTS; i++)
        if (object[i].kind == LOCK && object[i].lock == a)
            release(&object[i]);
    object_t *o = allocate(LOCK, path, entry);
    if (!o)
        return NO_FREE_STORE;
    o->lock = a;
    o->exclusive = access == EXCLUSIVE;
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

/* the path of path's side file: 1, or 0 where there can be none */
static int meta_path(char *out /* PATH_MOST */, const char *path)
{
    uint32_t n = length_of(path);
    if (!n || n + sizeof META > PATH_MOST)
        return 0;
    copy(out, path, n);
    copy(out + n, META, sizeof META);
    return 1;
}

typedef struct {
    uint32_t protect;
    char comment[COMMENT_MOST + 1];
} meta_t;

static const char flag_letters[] = "hsparwed";          /* bit 7 to bit 0; of rwed a set bit says "not allowed" */

/* what path's side file says: 1, or 0 if there is none to read */
static int meta_read(const char *path, meta_t *m)
{
    static uint8_t text[META_MOST] __attribute__((aligned(64)));
    char side[PATH_MOST];
    share_entry_t e;

    if (!meta_path(side, path) || share_lookup(&folder, side, &e) != 1 || e.directory || e.size < 8)
        return 0;
    uint32_t n = e.size < META_MOST ? (uint32_t)e.size : META_MOST;
    if (share_read(&e, 0, text, n) != (int32_t)n)
        return 0;
    m->protect = 0;
    for (int i = 0; i < 8; i++) {
        int on = text[i] == (uint8_t)flag_letters[i];
        if (on != (i >= 4))
            m->protect |= 0x80u >> i;
    }
    /* after the flags, a date and a time, each with a space before it */
    uint32_t at = 8, spaces = 0, k = 0;
    while (at < n && spaces < 3 && text[at] != '\n')
        spaces += text[at++] == ' ';
    while (spaces == 3 && at < n && text[at] != '\n' && text[at] != '\r' && k < COMMENT_MOST)
        m->comment[k++] = (char)text[at++];
    m->comment[k] = 0;
    return 1;
}

/* fill a FileInfoBlock: 0, or an error */
static uint32_t examine(uint32_t b, const share_entry_t *e, int root, uint32_t key, const char *path)
{
    /* path: its place below the folder where it may have a side file, else 0 */
    uint8_t *f = guest(baddr(b), FIB_SIZE);
    if (!f)
        return OBJECT_WRONG_TYPE;
    uint32_t type = root ? 1u : e->directory ? 2u : (uint32_t)-3;
    uint32_t size = (uint32_t)e->size;

    zero(f, FIB_SIZE);
    put32(f + 0, key);                      /* fib_DiskKey */
    put32(f + 4, type);                     /* fib_DirEntryType */
    put_bstr(f + 8, root ? V->name : e->name);
    put32(f + 120, type);                   /* fib_EntryType */
    put32(f + 124, size);
    put32(f + 128, (size + 511) / 512);     /* fib_NumBlocks */
    /* read-only: no writing or deleting; a file whose archive bit is clear has been archived */
    uint32_t protect = 0;
    if (!root && (e->attr & H6_ATTR_READ_ONLY))
        protect |= 0x05;                    /* FIBF_WRITE | FIBF_DELETE, set for "not allowed" */
    if (!e->directory && !(e->attr & H6_ATTR_ARCHIVE))
        protect |= 0x10;                    /* FIBF_ARCHIVE */
    meta_t m;
    if (is_cd()) {
        protect = e->attr;                  /* iso_h6.h: as the disc has them */
    } else if (path && !root && meta_read(path, &m)) {
        protect = m.protect;
        put_bstr(f + 144, m.comment);       /* fib_Comment */
    }
    put32(f + 116, protect);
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

    /* fib_DiskKey: the folder's entry the last name ended at. Entries do not move when others are removed */
    uint32_t after = get32(f);
    share_entry_t e;
    int r;

    if (!o->listing || o->dir_index != after) {
        o->listing = 0;
        if (dir_open(dir, &o->dir))
            return NOT_VALIDATED;
        o->metas = 0;
        while (!is_cd() && !o->metas && share_dir_next(&o->dir, &e) == 1)
            o->metas = is_meta(e.name);
        if (dir_open(dir, &o->dir))
            return NOT_VALIDATED;
        o->listing = 1;
    }
    do
        r = dir_next(&o->dir, &e);
    while (r == 1 && (o->dir.seen <= after || !shown(&e)));
    if (r != 1) {
        o->listing = 0;
        return r ? NOT_VALIDATED : NO_MORE_ENTRIES;
    }
    o->dir_index = o->dir.seen;
    char child[PATH_MOST];
    uint32_t n = length_of(o->path), m = length_of(e.name);
    int here = o->metas && n + m + 2 <= PATH_MOST;
    if (here) {
        copy(child, o->path, n);
        if (n)
            child[n++] = '/';
        copy(child + n, e.name, m + 1);
    }
    return examine(b, &e, 0, o->dir.seen, here ? child : 0);
}

static uint32_t disk_info(uint32_t b)
{
    uint8_t *d = guest(baddr(b), INFO_SIZE);
    if (!d)
        return OBJECT_WRONG_TYPE;
    int busy = 0;
    for (int i = 1; i < OBJECTS; i++)
        busy |= object[i].kind != FREE;

    uint64_t size = 0, room = 0;
    uint32_t blocks = 0x10000, used = 0x10000;      /* nothing to write it with: full, as a disk that takes nothing more is */
    if (is_cd()) {
        size = V->disc_file.size / 512;
        blocks = used = size > 0x7fffffff ? 0x7fffffff : (uint32_t)size;
    } else if (store && !store->space(&size, &room)) {
        size /= 512;
        room /= 512;
        blocks = size > 0x7fffffff ? 0x7fffffff : (uint32_t)size;
        used = room < blocks ? blocks - (uint32_t)room : 0;
    }

    zero(d, INFO_SIZE);
    put32(d + 8, writable() ? 82 : 80);          /* id_DiskState: validated, or write protected */
    put32(d + 12, blocks);                  /* id_NumBlocks */
    put32(d + 16, used);                    /* id_NumBlocksUsed */
    put32(d + 20, 512);
    int empty = is_cd() && (!V->disc_in || V->disc_new);
    put32(d + 24, empty ? ID_NO_DISK : ID_DOS_DISK);
    put32(d + 28, empty ? 0 : volume >> 2);
    put32(d + 32, busy ? DOSTRUE : 0);
    return 0;
}

/* the volume's DosList entry, at v */
static void fill_volume(uint8_t *entry, uint32_t v)
{
    volume = v;
    zero(entry, VOLUME_SIZE);
    put32(entry + 4, 2);                    /* dol_Type: DLT_VOLUME */
    put32(entry + 8, port);                 /* dol_Task */
    if (is_cd()) {                          /* dol_VolumeDate: DOS tells volumes of one name apart by it */
        put32(entry + 16, folder.days);
        put32(entry + 20, folder.mins);
        put32(entry + 24, folder.ticks);
    }
    put32(entry + 32, ID_DOS_DISK);         /* dol_DiskType */
    put32(entry + 40, (volume + 44) >> 2);  /* dol_Name */
    put_bstr(entry + 44, V->name);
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
    if (!is_cd())                           /* its handler asks for the volume as after a change */
        fill_volume(entry, v);
    put32(node + 8, port);                  /* dn_Task: packets for SH0: come to the handler */
    started = 1;
    say("[H6] the stick's %s is the volume %s:\n", folder_path, V->name);
    return 0;
}

/* ---- changes --------------------------------------------------------------------------------------------------- */

/* the volume read afresh */
static void find_own(void)
{
    share_entry_t e;
    own = share_lookup(0, "baremetal", &e) == 1 && e.directory ? e.cluster : 0;
    settings = share_lookup(0, "/trapdoor/config", &e) == 1 && e.directory ? e.cluster : 0;
}

/* the stick has been written: whatever was read from it is out of date */
static void look_again(void)
{
    present = stick && !share_open(stick) && share_lookup(0, folder_path, &folder) == 1 && folder.directory;
    if (present)
        find_own();
    else
        zero(&folder, sizeof folder);           /* every look in it now fails */
    copy(&object[0].entry, &folder, sizeof folder);
    object[0].seen = epoch;
}

/* is the image still the file that was opened? Where it is not, somebody has taken the disc out */
static void look_at_disc(void)
{
    share_entry_t e;

    if (!V->disc_in || (stick && !share_open(stick) && share_lookup(0, folder_path, &e) == 1 && !e.directory &&
                        e.cluster == V->disc_file.cluster && e.size == V->disc_file.size))
        return;
    h6_iso_close();
    folder_path[0] = 0;
    V->disc_in = 0;
    V->disc_new = 1;
    V->disc++;
}

/* every volume: the change may be in any of their folders */
static void changed(void)
{
    volume_t *was = V;

    epoch++;
    for (int i = 0; i < VOLUMES; i++) {
        V = &volumes[i];
        if (is_cd())
            look_at_disc();
        else if (folder_path[0])
            look_again();
    }
    V = was;
}

/* the path from the stick's root */
static void full_path(char *out /* 2 * PATH_MOST */, const char *path)
{
    uint32_t n = length_of(folder_path);
    copy(out, folder_path, n);
    if (*path) {
        if (n != 1 || out[0] != '/')            /* the whole stick is "/" */
            out[n++] = '/';
        copy(out + n, path, length_of(path));
        n += length_of(path);
    }
    out[n] = 0;
}

__attribute__((weak)) int h6_dosdir_disk(const char *path)
{
    (void)path;
    return 0;
}

/* may this be changed, as far as the stick and the machine go? 0, or an error */
static uint32_t may(const char *path)
{
    char full[2 * PATH_MOST];

    if (!writable())
        return WRITE_PROTECTED;
    for (const char *p = path; *p; p++)
        if (*p == '?')                          /* share_h6.c's stand-in: the writer could not find the name */
            return FILE_PROTECTED;
    if (keep_all)
        return FILE_PROTECTED;
    full_path(full, path);
    if (share_protected(full))
        return FILE_PROTECTED;
    for (int i = 0; i < keeping; i++)
        if (holds(full, kept[i]))
            return OBJECT_IN_USE;
    if (volumes[CD].disc_in && holds(full, volumes[CD].folder_path_))
        return OBJECT_IN_USE;
    return h6_dosdir_disk(full) ? OBJECT_IN_USE : 0;
}

static int good_name(const char *name)
{
    uint32_t n = length_of(name);
    if (!n || n > NAME_MOST || name[n - 1] == '.' || name[n - 1] == ' ' || is_meta(name))
        return 0;
    for (const char *p = name; *p; p++) {
        uint8_t c = (uint8_t)*p;
        if (c < 32 || (c >= 127 && c < 160) || c == '"' || c == '*' || c == ':' || c == '<' || c == '>' || c == '?' ||
            c == '\\' || c == '|' || c == '/')
            return 0;
    }
    return 1;
}

/*
 * The object a lock and a name mean. There: path and entry are its, *there is 1. Not there but its folder is: path is
 * what it would be called, entry is the folder's, *there is 0. Else an error
 */
static uint32_t target(uint32_t lock_b, uint32_t name_b, char *path, share_entry_t *entry, int *there)
{
    object_t *dir = locked(lock_b);
    char name[256];

    *there = 0;
    if (!dir)
        return INVALID_LOCK;
    if (!bstr(name_b, name))
        return INVALID_COMPONENT_NAME;
    uint32_t error = refresh(dir);
    if (error)
        return error;
    copy(path, dir->path, length_of(dir->path) + 1);
    copy(entry, &dir->entry, sizeof *entry);
    error = follow(name, path, entry);
    if (!error) {
        *there = 1;
        return 0;
    }
    if (error != OBJECT_NOT_FOUND)
        return error;

    /* is it only the last part that is not there? */
    uint32_t cut = 0;
    for (uint32_t i = 0; name[i]; i++)
        if (name[i] == '/' || name[i] == ':')
            cut = i + 1;
    char last[256];
    copy(last, name + cut, length_of(name + cut) + 1);
    name[cut] = 0;
    if (!last[0])
        return error;
    copy(path, dir->path, length_of(dir->path) + 1);
    copy(entry, &dir->entry, sizeof *entry);
    error = follow(name, path, entry);
    if (error)
        return error;
    if (!entry->directory)
        return OBJECT_WRONG_TYPE;
    if (!good_name(last))
        return INVALID_COMPONENT_NAME;
    uint32_t at = length_of(path), more = length_of(last);
    if (at + more + 2 > PATH_MOST)
        return INVALID_COMPONENT_NAME;
    if (at)
        path[at++] = '/';
    copy(path + at, last, more + 1);
    return 0;
}

enum { DO_CREATE, DO_RESIZE, DO_MKDIR, DO_REMOVE, DO_ATTR, DO_DATE };

/* one change to path (below the folder): 0, or an error */
static uint32_t change(int what, const char *path, uint32_t x)
{
    char full[2 * PATH_MOST];
    int r = 0;

    full_path(full, path);
    switch (what) {
    case DO_CREATE: r = store->create(full); break;
    case DO_RESIZE: r = store->resize(full, x); break;
    case DO_MKDIR:  r = store->make_dir(full); break;
    case DO_REMOVE: r = store->remove(full); break;
    case DO_ATTR:   r = store->set_attributes(full, (uint8_t)x); break;
    case DO_DATE:   r = store->set_date(full, x); break;
    }
    changed();
    return (uint32_t)r;
}

#define QUIET_MS        1000u       /* with nothing changed for this long, the stick is asked to store */
#define UNSTORED_MS     5000u       /* and no later than this after a change, however busy the Amiga is */

static int unstored, touched, timing;
#define NONE_YET        0xffffffffu
static uint32_t last_kind = NONE_YET;       /* of the packet just worked on */
static uint32_t unstored_since, touched_at;

/* a change is done: the stick stores it in a while (h6_dosdir_poll) */
static uint32_t flushed(uint32_t error)
{
    if (store)
        unstored = touched = 1;
    return error;
}

/* store now: 0, or an error */
static uint32_t commit(void)
{
    int failed = unstored && store && store->flush();

    unstored = touched = timing = 0;
    return failed ? NOT_VALIDATED : 0;
}

void h6_dosdir_poll(uint32_t now_ms)
{
    if (!unstored)
        return;
    if (!timing) {
        timing = 1;
        unstored_since = touched_at = now_ms;
    }
    if (touched) {
        touched = 0;
        touched_at = now_ms;
    }
    if (now_ms - touched_at >= QUIET_MS || now_ms - unstored_since >= UNSTORED_MS)
        (void)commit();
}

static int meta_there(const char *side)
{
    share_entry_t e;
    return share_lookup(&folder, side, &e) == 1 && !e.directory;
}

static void meta_remove(const char *path)
{
    char side[PATH_MOST];
    if (meta_path(side, path) && meta_there(side))
        (void)change(DO_REMOVE, side, 0);
}

static char *digits(char *to, uint32_t value, int n)
{
    for (int i = n - 1; i >= 0; i--, value /= 10)
        to[i] = (char)('0' + value % 10);
    return to + n;
}

/* keep m for path, dated as path is; nothing where the stick's attributes say it all: 0, or an error */
static uint32_t meta_write(const char *path, const meta_t *m)
{
    static uint8_t text[META_MOST] __attribute__((aligned(64)));
    char side[PATH_MOST], full[2 * PATH_MOST];
    share_entry_t e;

    /* h s p set, or r or e taken away: the rest the stick has */
    if (!(m->protect & 0xea) && !m->comment[0]) {
        meta_remove(path);
        return 0;
    }
    if (!meta_path(side, path))
        return INVALID_COMPONENT_NAME;
    uint32_t error = find(path, &e);
    if (error)
        return error;

    char *t = (char *)text;
    for (int i = 0; i < 8; i++)
        *t++ = !!(m->protect & (0x80u >> i)) != (i >= 4) ? flag_letters[i] : '-';
    *t++ = ' ';
    /* the stick's days count from 1978-01-01 */
    uint32_t days = e.days, year = 1978, month = 0;
    static const uint8_t length[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    while (days >= (!(year % 4) && year != 2100 ? 366u : 365u))
        days -= !(year++ % 4) && year != 2101 ? 366 : 365;
    while (days >= (uint32_t)(length[month] + (month == 1 && !(year % 4) && year != 2100)))
        days -= length[month] + (month == 1 && !(year % 4) && year != 2100), month++;
    t = digits(t, year, 4), *t++ = '-', t = digits(t, month + 1, 2), *t++ = '-', t = digits(t, days + 1, 2), *t++ = ' ';
    t = digits(t, e.mins / 60, 2), *t++ = ':', t = digits(t, e.mins % 60, 2), *t++ = ':';
    t = digits(t, e.ticks / 50, 2), *t++ = '.', t = digits(t, e.ticks % 50 * 2, 2), *t++ = ' ';
    for (const char *c = m->comment; *c; c++)
        *t++ = *c;
    *t++ = '\n';
    uint32_t n = (uint32_t)(t - (char *)text);

    /*
     * One of the same length is written over where it is: emptying it and filling it again costs the stick several writes
     * more, and a copy sets the date of each file after its flags
     */
    share_entry_t old;
    static uint8_t had[META_MOST] __attribute__((aligned(64)));
    if (share_lookup(&folder, side, &old) == 1 && !old.directory && old.size == n) {
        if (share_read(&old, 0, had, n) == (int32_t)n) {
            uint32_t i = 0;
            while (i < n && had[i] == text[i])
                i++;
            if (i == n)
                return 0;
        }
    } else {
        error = meta_there(side) ? change(DO_RESIZE, side, 0) : change(DO_CREATE, side, 0);
        if (error)
            return error;
    }
    full_path(full, side);
    error = (uint32_t)store->write(full, 0, text, n);
    changed();
    return error;
}

/*
 * A volume is called as its folder is, until the Amiga renames it: then the folder keeps the name in this file, which
 * is hidden as side files are, so the folder's own name, and whatever points at it, stay as they are
 */
#define VOLUME_FILE     ".volume" META

static int label_ok(const char *name, uint32_t n)
{
    if (!n || n > LABEL_MOST)
        return 0;
    for (uint32_t i = 0; i < n; i++)
        if ((uint8_t)name[i] < 0x20 || name[i] == ':' || name[i] == '/')
            return 0;
    return 1;
}

static void name_volume(void)
{
    static uint8_t kept_name[64] __attribute__((aligned(64)));
    share_entry_t e;

    if (V == &volumes[0]) {
        copy(V->name, SHARED_NAME, sizeof SHARED_NAME);
    } else {
        uint32_t n = length_of(folder_path), at = n;
        while (at && folder_path[at - 1] != '/')
            at--;
        uint32_t m = n - at < LABEL_MOST ? n - at : LABEL_MOST;
        copy(V->name, folder_path + at, m);
        V->name[m] = 0;
        if (!m)
            copy(V->name, "Stick", 6);
    }
    if (!present || share_lookup(&folder, VOLUME_FILE, &e) != 1 || e.directory || !e.size || e.size > LABEL_MOST)
        return;
    uint32_t n = (uint32_t)e.size;
    if (share_read(&e, 0, kept_name, n) == (int32_t)n && label_ok((const char *)kept_name, n)) {
        copy(V->name, kept_name, n);
        V->name[n] = 0;
    }
}

static uint32_t rename_volume(uint32_t name_b)
{
    static char name[256] __attribute__((aligned(64)));
    char full[2 * PATH_MOST];
    uint8_t *entry = guest(volume, VOLUME_SIZE);

    if (!entry || !bstr(name_b, name))
        return OBJECT_WRONG_TYPE;
    uint32_t n = length_of(name), error = may(VOLUME_FILE);
    if (!label_ok(name, n))
        return INVALID_COMPONENT_NAME;
    if (error)
        return error;
    error = meta_there(VOLUME_FILE) ? change(DO_RESIZE, VOLUME_FILE, 0) : change(DO_CREATE, VOLUME_FILE, 0);
    if (error)
        return error;
    full_path(full, VOLUME_FILE);
    error = (uint32_t)store->write(full, 0, name, n);
    changed();
    if (error)
        return error;
    copy(V->name, name, n + 1);
    put_bstr(entry + 44, V->name);
    return flushed(0);
}

/* path's flags and comment, from its side file or else from the stick's attributes */
static void meta_now(const char *path, const share_entry_t *e, meta_t *m)
{
    if (meta_read(path, m))
        return;
    m->comment[0] = 0;
    m->protect = (e->attr & H6_ATTR_READ_ONLY ? 0x05u : 0) | (!e->directory && !(e->attr & H6_ATTR_ARCHIVE) ? 0x10u : 0);
}

static uint32_t open_file(uint32_t type, uint32_t handle_b, uint32_t lock_b, uint32_t name_b)
{
    uint8_t *handle = guest(baddr(handle_b), HANDLE_SIZE);
    char path[PATH_MOST];
    share_entry_t e;
    int there;

    if (!handle)
        return OBJECT_WRONG_TYPE;
    uint32_t error = target(lock_b, name_b, path, &e, &there);
    if (error)
        return error;
    if (there && e.directory)
        return OBJECT_WRONG_TYPE;
    if (!there && type == ACTION_FINDINPUT)
        return OBJECT_NOT_FOUND;
    if (in_use(path, type != ACTION_FINDOUTPUT, 0))
        return OBJECT_IN_USE;
    /* the slot first, so that nothing is changed when there is none */
    object_t *o = allocate(OPEN, path, &e);
    if (!o)
        return NO_FREE_STORE;
    o->exclusive = type == ACTION_FINDOUTPUT;

    if (!there || type == ACTION_FINDOUTPUT) {
        error = may(path);
        if (!error && there && (e.attr & H6_ATTR_READ_ONLY))
            error = FILE_PROTECTED;
        if (!error && !there)
            error = change(DO_CREATE, path, 0);
        else if (!error && e.size)
            error = change(DO_RESIZE, path, 0);
        if (!error && type == ACTION_FINDOUTPUT)
            meta_remove(path);
        if (!error && !(error = find(path, &o->entry))) {
            o->seen = epoch;
            o->written = 1;
        }
        if (error) {
            release(o);
            return error;
        }
    }
    put32(handle + 36, key_of(o));          /* fh_Arg1 */
    return 0;
}

static uint32_t delete_object(uint32_t lock_b, uint32_t name_b)
{
    char path[PATH_MOST];
    share_entry_t e;
    int there;

    uint32_t error = target(lock_b, name_b, path, &e, &there);
    if (error)
        return error;
    if (!there)
        return OBJECT_NOT_FOUND;
    if (!path[0] || in_use(path, 0, 0))
        return OBJECT_IN_USE;
    if ((error = may(path)))
        return error;
    if (e.attr & H6_ATTR_READ_ONLY)
        return DELETE_PROTECTED;
    error = change(DO_REMOVE, path, 0);
    if (!error)
        meta_remove(path);
    return flushed(error);
}

static uint32_t create_dir(uint8_t *request, uint32_t lock_b, uint32_t name_b, uint32_t *res1)
{
    char path[PATH_MOST];
    share_entry_t e;
    int there;

    uint32_t error = target(lock_b, name_b, path, &e, &there);
    if (error)
        return error;
    if (there)
        return OBJECT_EXISTS;
    if ((error = may(path)))
        return error;
    /* nothing is made when there can be no lock on it */
    int room = 0;
    for (int i = 1; i < OBJECTS; i++)
        room |= object[i].kind == FREE;
    if (!room || !guest(get32(request + RQ_SPARE), LOCK_SIZE))
        return NO_FREE_STORE;
    error = flushed(change(DO_MKDIR, path, 0));
    if (!error)
        error = find(path, &e);
    if (!error)
        error = make_lock(request, path, &e, SHARED, res1);
    return error;
}

static uint32_t rename_object(uint32_t lock_b, uint32_t name_b, uint32_t to_lock_b, uint32_t to_name_b)
{
    char from[PATH_MOST], to[PATH_MOST], full[2 * PATH_MOST], full_to[2 * PATH_MOST];
    share_entry_t e, f;
    int there, to_there;

    uint32_t error = target(lock_b, name_b, from, &e, &there);
    if (error)
        return error;
    if (!there)
        return OBJECT_NOT_FOUND;
    if (!from[0])
        return OBJECT_IN_USE;
    error = target(to_lock_b, to_name_b, to, &f, &to_there);
    if (error)
        return error;
    if (to_there) {
        if (!same_name(from, to))
            return OBJECT_EXISTS;
        /* a change of case only: the new last part as it was asked for */
        char name[256];
        if (!bstr(to_name_b, name))
            return INVALID_COMPONENT_NAME;
        uint32_t cut = 0;
        for (uint32_t i = 0; name[i]; i++)
            if (name[i] == '/' || name[i] == ':')
                cut = i + 1;
        uint32_t at = length_of(to);
        while (at && to[at - 1] != '/')
            at--;
        if (!good_name(name + cut) || length_of(name + cut) != length_of(to + at))
            return 0;                       /* "dir/" or the like: nothing to do */
        copy(to + at, name + cut, length_of(name + cut));
    } else if (holds(from, to)) {
        return OBJECT_IN_USE;               /* a folder into itself */
    }
    if ((error = may(from)) || (error = may(to)))
        return error;

    /* locks on what moves follow it: will their paths still fit? */
    uint32_t n = length_of(from), m = length_of(to);
    for (int i = 1; i < OBJECTS; i++)
        if (object[i].kind != FREE && holds(from, object[i].path) && length_of(object[i].path) - n + m >= PATH_MOST)
            return INVALID_COMPONENT_NAME;

    full_path(full, from);
    full_path(full_to, to);
    error = (uint32_t)store->rename(full, full_to);
    changed();
    char side[PATH_MOST], side_to[PATH_MOST];
    if (!error && meta_path(side, from) && meta_path(side_to, to)) {
        int moves = meta_there(side);
        if (!same_name(from, to))
            meta_remove(to);                /* one left over from another file of that name */
        if (moves) {
            full_path(full, side);
            full_path(full_to, side_to);
            (void)store->rename(full, full_to);
            changed();
        }
    }
    if (!error)
        for (int i = 1; i < OBJECTS; i++) {
            object_t *o = &object[i];
            if (o->kind == FREE || !holds(from, o->path))
                continue;
            char rest[PATH_MOST];
            copy(rest, o->path + n, length_of(o->path + n) + 1);
            copy(o->path, to, m);
            copy(o->path + m, rest, length_of(rest) + 1);
        }
    return flushed(error);
}

/* an AmigaDOS DateStamp as the stick keeps a date */
static uint32_t stick_date(uint32_t days, uint32_t mins, uint32_t ticks)
{
    static const uint8_t length[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint32_t year = 1980, month = 0;

    if (days < 730)
        return 1u << 21 | 1u << 16;                 /* 1980-01-01, the earliest there is */
    days -= 730;
    if (days > 46000)
        days = 46000;
    for (;;) {
        uint32_t n = !(year % 4) && year != 2100 ? 366 : 365;
        if (days < n)
            break;
        days -= n;
        year++;
    }
    for (;;) {
        uint32_t n = length[month] + (month == 1 && !(year % 4) && year != 2100);
        if (days < n)
            break;
        days -= n;
        month++;
    }
    if (mins > 1439)
        mins = 1439;
    if (ticks > 2999)
        ticks = 2999;
    return (year - 1980) << 25 | (month + 1) << 21 | (days + 1) << 16 | (mins / 60) << 11 | (mins % 60) << 5 |
           ticks / 100;
}

/* ACTION_SET_PROTECT, ACTION_SET_DATE, ACTION_SET_COMMENT */
static uint32_t set_object(uint32_t type, uint32_t lock_b, uint32_t name_b, uint32_t value)
{
    char path[PATH_MOST], comment[256];
    share_entry_t e;
    int there;

    uint32_t error = target(lock_b, name_b, path, &e, &there);
    if (error)
        return error;
    if (!there)
        return OBJECT_NOT_FOUND;
    if ((error = may(path)))
        return error;
    meta_t m;
    if (!path[0])
        return type == ACTION_SET_COMMENT ? 0 : OBJECT_IN_USE;
    if (type == ACTION_SET_COMMENT) {
        if (!bstr(value, comment))
            return OBJECT_WRONG_TYPE;
        uint32_t n = length_of(comment);
        if (n > COMMENT_MOST)
            return COMMENT_TOO_BIG;
        meta_now(path, &e, &m);
        copy(m.comment, comment, n + 1);
        return flushed(meta_write(path, &m));
    }
    if (type == ACTION_SET_DATE) {
        const uint8_t *d = guest(value, 12);
        if (!d)
            return OBJECT_WRONG_TYPE;
        error = change(DO_DATE, path, stick_date(get32(d), get32(d + 4), get32(d + 8)));
        if (!error && meta_read(path, &m))
            error = meta_write(path, &m);
        return flushed(error);
    }
    /*
     * The stick has "read-only" (no w and no d, always both) and the archive bit: taking either w or d away sets it,
     * and giving either back clears it, or "protect file d add" would leave the file as it was. The side file has all
     */
    meta_now(path, &e, &m);
    uint32_t denied = value & 0x05;
    uint32_t attr = ((e.attr & H6_ATTR_READ_ONLY) ? denied == 0x05 : denied != 0) ? H6_ATTR_READ_ONLY : 0;
    if (!(value & 0x10))
        attr |= H6_ATTR_ARCHIVE;
    m.protect = (value & 0xfa) | (attr & H6_ATTR_READ_ONLY ? 0x05u : 0);
    /* a copy sets the protection of every file it made: usually what it already has */
    error = attr == (e.attr & (H6_ATTR_READ_ONLY | H6_ATTR_ARCHIVE)) ? 0 : change(DO_ATTR, path, attr);
    if (!error)
        error = meta_write(path, &m);
    return flushed(error);
}

/* one piece of a write. MORE in the request if there is another to come */
static uint32_t write_file(uint8_t *request, uint32_t packet, object_t *o, uint32_t buffer, uint32_t wanted,
                           uint32_t *res1)
{
    uint32_t done = pending == packet ? pending_done : 0;
    pending = 0;

    uint32_t error = may(o->path);
    if (!error)
        error = refresh(o);
    if (error)
        return error;
    if (o->entry.attr & H6_ATTR_READ_ONLY)
        return FILE_PROTECTED;
    if (wanted > 0x7fffffff)
        return SEEK_ERROR;
    if (o->position > o->entry.size)
        return SEEK_ERROR;
    if (wanted > 0x7fffffff - o->position)
        return TOO_BIG;
    if (done > wanted)
        done = 0;
    uint32_t n = wanted - done < CHUNK ? wanted - done : CHUNK;

    if (n) {
        const uint8_t *from = guest(buffer, wanted);
        if (!from)
            return SEEK_ERROR;
        char full[2 * PATH_MOST];
        full_path(full, o->path);
        error = (uint32_t)store->write(full, o->position + done, from + done, n);
        o->written = 1;
        changed();
        if (error)
            return error;
        done += n;
    }
    if (done < wanted) {
        pending = packet;
        pending_done = done;
        put32(request + RQ_FLAGS, MORE);
    } else {
        o->position += wanted;
        *res1 = wanted;
    }
    return 0;
}

static uint32_t set_file_size(object_t *o, uint32_t offset, uint32_t mode, uint32_t *res1)
{
    uint32_t error = may(o->path);
    if (!error)
        error = refresh(o);
    if (error)
        return error;
    if (o->entry.attr & H6_ATTR_READ_ONLY)
        return FILE_PROTECTED;
    int64_t from = mode == DOSTRUE ? 0 : mode == 0 ? (int64_t)o->position : mode == 1 ? (int64_t)o->entry.size : -1;
    int64_t to = from + (int32_t)offset;
    if (from < 0 || to < 0 || to > 0x7fffffff)
        return SEEK_ERROR;
    error = change(DO_RESIZE, o->path, (uint32_t)to);
    o->written = 1;
    if (error)
        return error;
    for (int i = 1; i < OBJECTS; i++)
        if (object[i].kind == OPEN && same_name(object[i].path, o->path) && object[i].position > (uint32_t)to)
            object[i].position = (uint32_t)to;
    *res1 = (uint32_t)to;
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
    uint32_t stale = refresh(o);
    if (stale)
        return stale;
    uint32_t left = o->position < o->entry.size ? (uint32_t)o->entry.size - o->position : 0;
    uint32_t total = wanted < left ? wanted : left;
    if (done > total)
        done = 0;
    uint32_t n = total - done < CHUNK ? total - done : CHUNK;

    if (n) {
        uint8_t *to = guest(buffer, total);
        if (!to)
            return SEEK_ERROR;
        if (read_at(&o->entry, (uint64_t)o->position + done, to + done, n) != (int32_t)n)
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

    case ACTION_FLUSH:
        error = commit();
        break;

    case ACTION_IS_FILESYSTEM:
    case ACTION_INHIBIT:
    case ACTION_MORE_CACHE:
        break;

    case ACTION_CHANGE_MODE:                            /* of a lock (0) or an open file (1) */
        o = arg[0] == 0 ? locked(arg[1]) : arg[0] == 1 ? keyed(arg[1], OPEN) : 0;
        if (o && o != &object[0]) {
            int exclusive = arg[2] == EXCLUSIVE || arg[2] == ACTION_FINDOUTPUT;
            if (in_use(o->path, !exclusive, o))
                error = OBJECT_IN_USE;
            else
                o->exclusive = exclusive;
        }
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
        } else if (!(error = refresh(o))) {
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
        else if (!(error = refresh(o)))
            error = make_lock(request, o->path, &o->entry, SHARED, &res1);
        break;

    case ACTION_COPY_DIR_FH:
        o = keyed(arg[0], OPEN);
        if (!o)
            error = INVALID_LOCK;
        else if (!(error = refresh(o)))
            error = make_lock(request, o->path, &o->entry, SHARED, &res1);
        break;

    case ACTION_PARENT:
    case ACTION_PARENT_FH:
        o = type == ACTION_PARENT ? locked(arg[0]) : keyed(arg[0], OPEN);
        if (!o) {
            error = INVALID_LOCK;
        } else if (is_cd() && (error = refresh(o))) {
            break;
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
        else if (!same_name(a->path, b->path) || (is_cd() && a->seen != b->seen))
            res1 = 0;
        break;
    }

    case ACTION_EXAMINE_OBJECT:
        o = locked(arg[0]);
        if (!o)
            error = INVALID_LOCK;
        else if (!(error = refresh(o)))
            error = examine(arg[1], &o->entry, !o->path[0], 0, o->path);
        break;

    case ACTION_EXAMINE_FH:
        o = keyed(arg[0], OPEN);
        if (!o)
            error = INVALID_LOCK;
        else if (!(error = refresh(o)))
            error = examine(arg[1], &o->entry, 0, 0, o->path);
        break;

    case ACTION_EXAMINE_NEXT:
        o = locked(arg[0]);
        if (!o)
            error = INVALID_LOCK;
        else if (!(error = refresh(o)))
            error = examine_next(o, &o->entry, arg[1]);
        break;

    case ACTION_DISK_INFO:
        error = disk_info(arg[0]);
        break;

    case ACTION_INFO:
        error = locked(arg[0]) ? disk_info(arg[1]) : INVALID_LOCK;
        break;

    case ACTION_FINDINPUT:
    case ACTION_FINDOUTPUT:
    case ACTION_FINDUPDATE:
        if (!writable() && type != ACTION_FINDINPUT)
            error = WRITE_PROTECTED;
        else
            error = open_file(type, arg[0], arg[1], arg[2]);
        break;

    case ACTION_FH_FROM_LOCK: {
        uint8_t *handle = guest(baddr(arg[0]), HANDLE_SIZE);
        o = arg[1] ? locked(arg[1]) : 0;
        if (!handle || !o) {
            error = INVALID_LOCK;
        } else if ((error = refresh(o))) {
            break;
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
        if ((error = refresh(o)))
            break;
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
        if (!o) {
            error = INVALID_LOCK;
        } else {
            int written = o->written;
            release(o);
            if (written)
                error = flushed(0);
        }
        break;

    case ACTION_WRITE:
    case ACTION_SET_FILE_SIZE:
        failed = DOSTRUE;
        o = keyed(arg[0], OPEN);
        if (!writable())
            error = WRITE_PROTECTED;
        else if (!o)
            error = INVALID_LOCK;
        else if (type == ACTION_WRITE)
            error = write_file(request, packet, o, arg[1], arg[2], &res1);
        else
            error = set_file_size(o, arg[1], arg[2], &res1);
        break;

    case ACTION_DELETE_OBJECT:
        error = writable() ? delete_object(arg[0], arg[1]) : WRITE_PROTECTED;
        break;

    case ACTION_CREATE_DIR:
        error = writable() ? create_dir(request, arg[0], arg[1], &res1) : WRITE_PROTECTED;
        break;

    case ACTION_RENAME_OBJECT:
        error = writable() ? rename_object(arg[0], arg[1], arg[2], arg[3]) : WRITE_PROTECTED;
        break;

    case ACTION_SET_PROTECT:
    case ACTION_SET_DATE:
    case ACTION_SET_COMMENT:
        error = writable() ? set_object(type, arg[1], arg[2], arg[3]) : WRITE_PROTECTED;
        break;

    case ACTION_RENAME_DISK:
        error = writable() ? rename_volume(arg[0]) : WRITE_PROTECTED;
        break;

    case ACTION_MAKE_LINK:
    case ACTION_SET_OWNER:
        error = writable() ? ACTION_NOT_KNOWN : WRITE_PROTECTED;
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
    if (!p)
        return;
    /* whose it is: a handler says in its first packet (dn_Startup), and after that its request block does */
    volume_t *found = 0;
    uint32_t unit = get32(p + 24);
    if (get32(p + 8) == ACTION_STARTUP && unit < VOLUMES && volumes[unit].present_ && !volumes[unit].started_) {
        found = &volumes[unit];
        found->request = address;
    }
    for (int i = VOLUMES - 1; i >= 0 && !found; i--)
        if (volumes[i].request == address)
            found = &volumes[i];
    V = found ? found : &volumes[0];
    if (V->queued_ && V->queued_ != packet)
        V->queued_ = 0;                        /* the handler has moved on: the Amiga was reset, or scribbles */
    last_kind = get32(p + 8);
    /*
     * The writes an answer makes are queued, and done one for each time the handler asks again: the Amiga runs in
     * between. It hears the answer when the last is done
     */
    if (V->queued_ == packet) {
        (void)h6_queue_step();
    } else {
        V->losses_ = h6_queue_losses();
        h6_queue_hold(1);
        answer(request, packet, p);
        h6_queue_hold(0);
        V->queued_more_ = (get32(request + RQ_FLAGS) & MORE) != 0;
        if (!h6_queue_pending() && V->losses_ == h6_queue_losses())
            return;
        V->queued_ = packet;
        put32(request + RQ_FLAGS, get32(request + RQ_FLAGS) | MORE);
        return;
    }
    if (V->losses_ != h6_queue_losses()) {      /* the stick did not take them: what it has now is not known */
        uint32_t action = get32(p + 8);
        put32(p + 12, action == ACTION_READ || action == ACTION_WRITE ? DOSTRUE : 0);
        put32(p + 16, NOT_VALIDATED);
        pending = 0;
        V->queued_ = 0;
        if (store)
            h6_store_changed();
        return;
    }
    if (h6_queue_pending()) {
        put32(request + RQ_FLAGS, MORE);
        return;
    }
    V->queued_ = 0;
    if (V->queued_more_)
        put32(request + RQ_FLAGS, MORE);
}

/* CD0:'s handler, with memory for a new volume, has taken the old one off DOS's list: what is in the drive now */
static void disc_at(uint32_t address)
{
    uint8_t *request = guest(address, RQ_SIZE);
    uint32_t flags = VOLUME_FREE;

    V = &volumes[CD];
    if (!request || !started || V->request != address)
        return;
    uint32_t v = get32(request + RQ_VOLUME);
    uint8_t *entry = guest(v, VOLUME_SIZE);
    for (int i = 1; i < OBJECTS; i++)
        if (object[i].kind != FREE)
            flags = 0;
    volume = 0;
    if (V->disc_in && entry && !(v & 3)) {
        fill_volume(entry, v);
        V->disc_new = 0;
        flags |= DISC_IN;
        say("[H6] %s is the disc %s: in CD0:\n", folder_path, V->name);
    }
    put32(request + RQ_FLAGS, flags);
}

int h6_dosdir_kind(uint32_t *kind)
{
    if (last_kind == NONE_YET)
        return 0;
    *kind = last_kind;
    last_kind = NONE_YET;
    return 1;
}

/* ---- the board ------------------------------------------------------------------------------------------------- */

/* the disc's name, or one for it */
static void name_disc(void)
{
    const char *label = h6_iso_label();
    uint32_t n = 0;

    for (; label[n] && n < LABEL_MOST; n++)
        V->name[n] = label[n] == '?' ? '_' : label[n];
    V->name[n] = 0;
    if (!n)
        copy(V->name, "CD", 3);
}

/* open the image at folder_path: 1, or 0 if it cannot be */
static int open_disc(void)
{
    if (!stick || !folder_path[0] || share_open(stick) || share_lookup(0, folder_path, &V->disc_file) != 1 ||
        h6_iso_open(&V->disc_file))
        return 0;
    h6_iso_root(&folder);
    name_disc();
    return 1;
}

/* there is another disc in the drive, or none; the root's object is always the one in it */
static void disc_changed(int in)
{
    V->disc_in = in;
    V->disc_new = 1;
    V->disc++;
    pending = 0;
    object[0].kind = LOCK;
    object[0].path[0] = 0;
    object[0].listing = 0;
    object[0].seen = V->disc;
    copy(&object[0].entry, &folder, sizeof folder);
}

static void look_at_volume(void)
{
    for (int i = 0; i < OBJECTS; i++)
        release(&object[i]);
    started = 0;
    pending = port = volume = 0;
    V->request = 0;
    if (is_cd()) {                              /* present is the configuration's: a drive can be empty */
        h6_iso_close();
        disc_changed(present && open_disc());
        return;
    }
    present = stick && folder_path[0] && !share_open(stick) && share_lookup(0, folder_path, &folder) == 1 &&
              folder.directory;

    if (present) {
        find_own();
        object[0].kind = LOCK;
        object[0].path[0] = 0;
        object[0].seen = epoch;
        copy(&object[0].entry, &folder, sizeof folder);
    }
    name_volume();
}

static void look(void)
{
    epoch++;
    for (int i = VOLUMES - 1; i >= 0; i--) {
        V = &volumes[i];
        look_at_volume();
        /* a folder that is a drive is booted from if it has what booting needs, device 0 before device 1 */
        share_entry_t e;
        if (i && i != CD)
            V->boot_priority = present && share_lookup(&folder, "s/startup-sequence", &e) == 1 && !e.directory
                                   ? 1 - i : -128;
    }
}

static void set_folder(volume_t *v, const char *path)
{
    uint32_t n = length_of(path);
    if (n >= PATH_MOST)
        n = 0;
    copy(v->folder_path_, path, n);
    v->folder_path_[n] = 0;
}

void h6_dosdir_folder(const char *path)
{
    set_folder(&volumes[0], path);
}

void h6_dosdir_drive(int device, const char *path)
{
    if (device < 0 || 1 + device >= CD)
        return;
    volume_t *v = &volumes[1 + device];
    set_folder(v, path);
}

void h6_dosdir_cd(const char *path)
{
    set_folder(&volumes[CD], path);
    volumes[CD].present_ = path[0] != 0;
}

int h6_dosdir_cd_change(const char *path)
{
    static char was[PATH_MOST];
    volume_t *before = V;
    int r = 0;

    V = &volumes[CD];
    if (!present) {
        r = 1;
    } else if (!path[0]) {
        if (V->disc_in) {
            h6_iso_close();
            folder_path[0] = 0;
            disc_changed(0);
        }
    } else if (!V->disc_in || !same_name(path, folder_path)) {
        copy(was, folder_path, PATH_MOST);
        int had = V->disc_in;
        set_folder(V, path);
        if (open_disc()) {
            disc_changed(1);
        } else {                                /* the one that is in stays */
            copy(folder_path, was, PATH_MOST);
            if (had && !open_disc())
                disc_changed(0);
            r = -1;
        }
    }
    V = before;
    return r;
}

const char *h6_dosdir_cd_path(void)
{
    return volumes[CD].present_ && volumes[CD].disc_in ? volumes[CD].folder_path_ : "";
}

int h6_dosdir_cd_drive(void)
{
    return volumes[CD].present_;
}

void h6_dosdir_store(const h6_store_t *s)
{
    (void)commit();          /* by the one that was */
    store = s;
}

void h6_dosdir_boot(int bootable, int priority)
{
    volumes[0].boot_priority = !bootable ? -128 : priority < -127 ? -127 : priority > 127 ? 127 : priority;
}

void h6_dosdir_read_only(int device, int read_only)
{
    if (device >= -1 && 1 + device < CD)
        volumes[1 + device].read_only = read_only;
}

int h6_dosdir_keep(const char *path)
{
    if (!path) {
        keeping = keep_all = 0;
        return 1;
    }
    uint32_t n = length_of(path);
    if (keeping == KEPT || n >= PATH_MOST) {
        keep_all = 1;
        return 0;
    }
    copy(kept[keeping++], path, n + 1);
    return 1;
}

int h6_dosdir_busy(const char *path)
{
    char full[2 * PATH_MOST];
    volume_t *was = V;
    int busy = volumes[CD].disc_in && holds(path, volumes[CD].folder_path_);

    for (int k = 0; k < CD && !busy; k++) {
        V = &volumes[k];
        for (int i = 1; i < OBJECTS && !busy; i++) {
            if (object[i].kind == FREE)
                continue;
            full_path(full, object[i].path);
            busy = holds(path, full);
        }
    }
    V = was;
    return busy;
}

void h6_dosdir_changed(void)
{
    if (stick)
        changed();
}

int h6_dosdir_init(share_raw_t raw)
{
    stick = raw;
    base = 0;
    look();
    return h6_dosdir_present();
}

void h6_dosdir_reset(void)
{
    (void)commit();
    (void)h6_queue_drain();
    for (int i = 0; i < VOLUMES; i++)
        volumes[i].queued_ = 0;
    base = 0;
    look();
}

int h6_dosdir_present(void)
{
    for (int i = 0; i < VOLUMES; i++)
        if (volumes[i].present_)
            return 1;
    return 0;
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
        uint32_t reg = (uint32_t)(far + i) - base, at = reg - DIAG_AT;
        uint8_t byte = at < sizeof dosdir_rom ? dosdir_rom[at] : 0;
        if (reg - REG_BOOT < VOLUMES)
            byte = (uint8_t)volumes[reg - REG_BOOT].boot_priority;
        else if (reg - REG_HERE < VOLUMES)
            byte = (uint8_t)volumes[reg - REG_HERE].present_;
        else if (reg == REG_CHANGED)
            byte = (uint8_t)volumes[CD].disc;
        v = v << 8 | byte;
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
    } else if (reg == REG_DISC && size == 4) {
        disc_at((uint32_t)value);
    } else if (reg == REG_DISC && size == 2) {
        high = (uint32_t)value << 16;
    } else if (reg == REG_DISC + 2 && size == 2) {
        disc_at(high | (uint32_t)(value & 0xffff));
    }
}
