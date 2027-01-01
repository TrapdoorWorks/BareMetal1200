/* Floppy disk images from the USB stick, chosen from a list on the TV: see floppy_h6.c */
#include <stdint.h>

#include "checkpoint_h6.h"
#include "config_h6.h"
#include "share_h6.h"

struct aga;

/* at power on: baremetal/df0.adf and df1.adf on the stick, if there, go into those drives */
void h6_floppy_boot(void);
void h6_menu_open(void);

/* while it all starts: the name, what is going on, and a bar of so many percent. 0 percent or less: nothing but black */
void h6_menu_splash(volatile uint32_t *tv, const char *step, int percent);
/* open it, or close it if it is open: 0, or -1 while the Amiga is off and it has to stay */
int h6_menu_toggle(void);
int h6_menu_showing(void);

/*
 * The machine's own settings, on the Machine page. For start_h6.c:
 * before anything else here, the H6's chip ID (all zeros: none, and Wi-Fi settings are not kept) and something that
 * differs between starts;
 */
void h6_menu_secret(const uint8_t chip_id[16], uint64_t seed);
/* the Wi-Fi network and passphrase the stick has: 1 if both are set */
int h6_menu_wifi(const char **name, const char **pass);
/* the adapter picked on the screen: 1 Ethernet, 2 Wi-Fi, 0 neither yet */
int h6_menu_link(void);
/* with the address set by hand: 1, and ip, netmask, gateway and DNS server (0: none). Read with the name */
int h6_menu_address(uint32_t address[4]);
/* the time server, once h6_menu_hostname() has been asked: "-" for none */
const char *h6_menu_time_server(void);

#define H6_VERSION  "0.1.0"
/* the name for net_config_t.hostname, read off the network settings at the first call with a stick in; */
const char *h6_menu_hostname(void);
/* and, defined there if at all, what is called when the name changes while the machine is up */
void h6_network_renamed(void);
/* the API or FTP was switched, or their password changed: the settings are saved (the start gives its own) */
void h6_access_changed(void);
/* the Machine page's settings for the web page; the same checks and files as the screen's own */
typedef struct {
    int zone;
    char host[64], ssid[64];
    int passphrase_set, api, ftp, password_set, key_set;
} h6_settings_t;
void h6_settings_get(h6_settings_t *out);
/* 0, -1 the value will not do, -2 not possible now; why in err */
int h6_settings_set(const char *name, const char *value, char *err, uint32_t room);
/* a disk image of baremetal/floppies, or with hard a drive file of baremetal/harddrives, as the screen's pages do it:
 * what is "new", "copy", "rename", "delete" or for a drive "tovhd" (an .hdf made a .vhd), to the other name of a copy or rename, mb the size of a new drive (100,
 * 250, 500, 1000 or 2000). A floppy is done on return; a drive's new file or copy goes on, shown by the screen and
 * told by h6_file_job(). 0, -1 the name or size will not do, -2 not now, -3 no such file; why in err */
int h6_disk_file(int hard, const char *what, const char *name, const char *to, uint32_t mb, char *err, uint32_t room);
/* 1 while a file is being written, with how far it is; the message is the screen's bottom line */
int h6_file_job(int *percent, char *message, uint32_t room);
/* at power on: a password in the clear in the network settings is replaced by its hash */
void h6_menu_access_convert(void);

/* a configuration's disk into DF0 or DF1, or with file 0 none */
void h6_floppy_drives(int count);      /* 1 to 4; the ones above are emptied */
void h6_floppy_set(int drive, const share_entry_t *file);

/* a keyboard report: 1 if it is the list's and not the Amiga's. Does no disk access */
int h6_menu_keyboard(const uint8_t report[8]);
/* a mouse report, likewise */
int h6_menu_mouse(int buttons, int dx, int dy);
/* and its wheel: notches, away from the user above zero */
void h6_menu_wheel(int notches);
/* the popup away, as when the Amiga restarts */
void h6_menu_close(void);

/* from the machine's loop, with the chips held: what the list was asked to do. 1 while the list is on the screen */
int h6_menu_poll(volatile uint32_t *tv);

/*
 * For the network API (api_h6.c), from the machine's loop before h6_menu_poll(). The screen follows what is changed.
 * err gets a reason; the results below 0 are api.h's
 */
enum { H6_MENU_OK = 0, H6_MENU_BAD = -1, H6_MENU_NOT_FOUND = -2, H6_MENU_CONFLICT = -3 };
enum { H6_MENU_ROMS, H6_MENU_HARDFILES, H6_MENU_FLOPPIES, H6_MENU_FOLDERS, H6_MENU_DISCS };

/* 1 while the screen has an unsaved edit, a question or a file job open */
int h6_menu_busy(void);

/* the floppy drives there are, and the file in one, below baremetal/ in UTF-8, "" for none */
int h6_menu_units(void);
const char *h6_menu_disk(int drive);
/* a file that has been read into a drive that has just been through h6_floppy_ready() */
void h6_menu_mount(int drive, const share_entry_t *file, const void *image, uint32_t size);
/* 0, or -1: the disk cannot be saved and stays in (not with discard) */
int h6_menu_eject(int drive, int discard);

/* the disc in CD0: as a configuration names it, "" for none; and another in the running Amiga, or none, as
 * h6_dosdir_cd_change() (1: there is no drive) */
const char *h6_menu_cd(void);
int h6_menu_cd_change(const char *path);

/* the files the screen offers for a setting, H6_MENU_ROMS and so on: look again, then one of them (not sorted) */
int h6_menu_offer(int what);
const char *h6_menu_offered(int what, int i);

/* names are Latin-1, as h6_config_list() gives them */
int h6_menu_config_find(const char *name, char found[H6_CONFIG_NAME_MAX + 1], char *err, uint32_t errlen);
int h6_menu_config_write(const char *name, const char *text, uint32_t length, char *err, uint32_t errlen);
int h6_menu_config_delete(const char *name, char *err, uint32_t errlen);
int h6_menu_config_rename(const char *name, const char *to, char *err, uint32_t errlen);
int h6_menu_config_default(const char *name, char *err, uint32_t errlen);       /* 0: no default */

void h6_menu_stop(void);
void h6_menu_start(void);

/*
 * The hard drives' checkpoints (checkpoint_h6.c). A drive: unit 0 or 1 of the configuration in use
 */
typedef struct {
    char image[H6_CONFIG_PATH_MAX + 1];     /* below baremetal/, UTF-8 */
    h6_cp_info_t cp;
    uint8_t busy, progress;                 /* 1 while it is being taken or merged, and how far, 0..100 */
    const char *error;                      /* why the last action on it failed, or "" */
} h6_menu_hd_t;
/* 1 and out, or 0 with no such drive */
int h6_menu_hd(int unit, h6_menu_hd_t *out);
enum { H6_MENU_TAKE, H6_MENU_REVERT, H6_MENU_MERGE };
/* mb: the size of a new checkpoint, 0 the usual. Only with the Amiga off. Take and merge go on after the answer */
int h6_menu_checkpoint(int unit, int action, uint32_t mb, char *err, uint32_t errlen);

/* defined by start_h6.c: the drives let go of their files, before an action (floppy_h6.c's own does nothing) */
void h6_drives_release(void);
