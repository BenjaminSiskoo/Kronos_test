#ifndef _MSC_VER
#include <stdbool.h>
#endif
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include <sys/stat.h>

#include <libretro.h>

#include <file/file_path.h>
#include <streams/file_stream.h>

#include "vdp1.h"
#include "vdp2.h"
#include "peripheral.h"
#include "smpc.h"
#include "cdbase.h"
#include "stv.h"
#include "yabause.h"
#include "yui.h"
#include "cheat.h"

#include "cs0.h"
#include "cs2.h"
#include "scsp.h"

#include "m68kcore.h"
#include "vidcs.h"
#include "movie.h"
#include "ygl.h"
#include "sh2int_kronos.h"
#include "threads.h"
#include "libretro_core_options.h"

/* MSVC has no PATH_MAX (MinGW defines it as 260 in limits.h). */
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* core.h maps snprintf to sprintf_s with MSVC: sprintf_s calls the invalid
   parameter handler (abort by default) when the text does not fit, instead
   of truncating it. Visual Studio 2015 and later have the C99 snprintf. */
#if defined(_MSC_VER) && (_MSC_VER >= 1900)
#undef snprintf
#endif

yabauseinit_struct yinit;

static char slash = PATH_DEFAULT_SLASH_C();

static char g_roms_dir[PATH_MAX];
static char g_save_dir[PATH_MAX];
static char g_system_dir[PATH_MAX];
static char bios_path[PATH_MAX];
static char stv_bios_path[PATH_MAX];
static char bup_path[PATH_MAX];
static char eeprom_dir[PATH_MAX];
static char addon_cart_path[PATH_MAX];
static char mpeg_rom_path[PATH_MAX];

static char game_basename[128];

static int game_width  = 320;
static int game_height = 224;
static int game_interlace;

static int window_width;
static int window_height;

static bool hle_bios_force = false;
/* Video CD Card: 0 = never plugged, 1 = always plugged (when its ROM is
   found), 2 = auto, plugged for Video CD discs only */
#define MPEG_CARD_DISABLED 0
#define MPEG_CARD_ENABLED  1
#define MPEG_CARD_AUTO     2
static int mpeg_card_mode = MPEG_CARD_AUTO;
static int addon_cart_type = CART_NONE;
static char netlink_port[8] = "1337";
static char netlink_host[256];
static int mesh_mode = ORIGINAL_MESH;
static int banding_mode = ORIGINAL_BANDING;
static int video_filter_type = 0;
static int upscale_filter_type = 0;
/* size of the last final blit (see YuiGetOutputSize) */
static int out_width = 0;
static int out_height = 0;

static int g_skipframe = 0;
static int g_videoformattype = -1;
static int g_usecache = 0;
static int g_sh2_fast_timing = 0;
static int resolution_mode = RES_ORIGINAL;
static int initial_resolution_mode = 0;
static int force_downsampling = 0;
static int numthreads = 4;
static int use_beetle_saves = 0;
static int wireframe_mode = 0;
static int stv_favorite_region = STV_REGION_EU;
static int language_id = LANGUAGE_ENGLISH;
static bool service_enabled = false;
static bool stv_mode = false;
static bool all_devices_ready = false;
static bool libretro_supports_bitmasks = false;
static bool rendering_started = false;
static int frame_expected = 0;
static bool in_retro_run = false;
static unsigned reported_region = (unsigned)-1;
static bool av_info_geometry_only = false;
static bool resolution_need_update = false;
static int16_t libretro_input_bitmask[12] = {-1,};
/* libretro.h, retro_set_controller_port_device(): RETRO_DEVICE_JOYPAD is
   assumed to be plugged into all ports until the frontend says otherwise.
   With RETRO_DEVICE_NONE (0), a frontend that never makes the call gave a
   Saturn with no controller. */
static int pad_type[12] = {
   RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD,
   RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD,
   RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD
};
static int multitap[2] = {0,0};
static unsigned players = 7;

// disk swapping
#define M3U_MAX_FILE 5
static char disk_paths[M3U_MAX_FILE][PATH_MAX];
static char disk_labels[M3U_MAX_FILE][PATH_MAX];
static struct retro_disk_control_callback retro_disk_control_cb;
static struct retro_disk_control_ext_callback retro_disk_control_ext_cb;
static unsigned disk_initial_index = 0;
static char disk_initial_path[PATH_MAX];
static unsigned disk_index = 0;
static unsigned disk_total = 0;
static bool disk_tray_open = false;

struct retro_perf_callback perf_cb;
retro_get_cpu_features_t perf_get_cpu_features_cb = NULL;

static retro_log_printf_t log_cb;
static retro_video_refresh_t video_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_environment_t environ_cb;
static retro_audio_sample_batch_t audio_batch_cb;

extern struct retro_hw_render_callback hw_render;

#define RETRO_DEVICE_3DPAD RETRO_DEVICE_ANALOG
#define RETRO_DEVICE_WHEEL RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_ANALOG, 0)

void retro_set_environment(retro_environment_t cb)
{
   environ_cb = cb;

#ifdef HAVE_CDROM
   struct retro_vfs_interface_info vfs_iface_info;
   vfs_iface_info.required_interface_version = 1;
   vfs_iface_info.iface                      = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &vfs_iface_info))
      filestream_vfs_init(&vfs_iface_info);
#endif

   libretro_set_core_options(environ_cb);

   static const struct retro_controller_description peripherals[] = {
       { "Saturn Pad", RETRO_DEVICE_JOYPAD },
       { "Saturn 3D Pad", RETRO_DEVICE_3DPAD },
       { "Saturn Wheel", RETRO_DEVICE_WHEEL },
       { "Saturn Mouse", RETRO_DEVICE_MOUSE },
       { "Saturn Keyboard", RETRO_DEVICE_KEYBOARD },
       { "None", RETRO_DEVICE_NONE },
   };

   static const struct retro_controller_info ports[] = {
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { peripherals, 6 },
      { NULL, 0 },
   };

   environ_cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)ports);
}
void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

// PERLIBRETRO
#define PERCORE_LIBRETRO 2

typedef struct
{
   unsigned id;
   unsigned key;
   unsigned player;
   const char *description;
}  KeyConfig_struct;

static KeyConfig_struct system_key_config[] =
{
   { RETRO_DEVICE_ID_JOYPAD_L2,     PERJAMMA_TEST,       0, "Test"      },
   { RETRO_DEVICE_ID_JOYPAD_R2,     PERJAMMA_SERVICE,    0, "Service"   },
   { RETRO_DEVICE_ID_JOYPAD_L3,     PERJAMMA_PAUSE,      0, "Pause"     },
#if 0
   { RETRO_DEVICE_ID_JOYPAD_R3,     PERJAMMA_MULTICART,  0, "Multicart" }, // multicart is unimplemented ?
#endif
};

// stv6b is used for 3P/3K games, let's use their usual layout
static KeyConfig_struct stv6b_key_config[] =
{
   { RETRO_DEVICE_ID_JOYPAD_SELECT, PERJAMMA_COIN1,      0, "Coin"      },
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_START1,     0, "Start"     },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERPAD_UP,           0, "Up"        },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT,  PERPAD_RIGHT,        0, "Right"     },
   { RETRO_DEVICE_ID_JOYPAD_DOWN,   PERPAD_DOWN,         0, "Down"      },
   { RETRO_DEVICE_ID_JOYPAD_LEFT,   PERPAD_LEFT,         0, "Left"      },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERPAD_A,            0, "Button 1"  },
   { RETRO_DEVICE_ID_JOYPAD_X,      PERPAD_B,            0, "Button 2"  },
   { RETRO_DEVICE_ID_JOYPAD_L,      PERPAD_C,            0, "Button 3"  },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERPAD_X,            0, "Button 4"  },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERPAD_Y,            0, "Button 5"  },
   { RETRO_DEVICE_ID_JOYPAD_R,      PERPAD_Z,            0, "Button 6"  },
   { RETRO_DEVICE_ID_JOYPAD_SELECT, PERJAMMA_COIN2,      1, "Coin"      },
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_START2,     1, "Start"     },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERJAMMA_P2_UP,      1, "Up"        },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT,  PERJAMMA_P2_RIGHT,   1, "Right"     },
   { RETRO_DEVICE_ID_JOYPAD_DOWN,   PERJAMMA_P2_DOWN,    1, "Down"      },
   { RETRO_DEVICE_ID_JOYPAD_LEFT,   PERJAMMA_P2_LEFT,    1, "Left"      },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERJAMMA_P2_BUTTON1, 1, "Button 1"  },
   { RETRO_DEVICE_ID_JOYPAD_X,      PERJAMMA_P2_BUTTON2, 1, "Button 2"  },
   { RETRO_DEVICE_ID_JOYPAD_L,      PERJAMMA_P2_BUTTON3, 1, "Button 3"  },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERJAMMA_P2_BUTTON4, 1, "Button 4"  },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERJAMMA_P2_BUTTON5, 1, "Button 5"  },
   { RETRO_DEVICE_ID_JOYPAD_R,      PERJAMMA_P2_BUTTON6, 1, "Button 6"  },
};

// Yatterman Plus (medal game): PERJAMMA_MEDAL is the chacker sensor S3 (start
// gate), PERJAMMA_HOPPER_BTN2 / PERJAMMA_MAGNET_BTN5 are the right / left medal
// entry sensors S1 / S2, they feed the payout pool. Medal entries with no
// chacker in between end in S ERR 310 / 311.
// Reset is on R3: R2 is already "Service" in system_key_config.
static KeyConfig_struct yattermnp_key_config[] =
{
   { RETRO_DEVICE_ID_JOYPAD_SELECT, PERJAMMA_COIN1,        0, "Coin"         },
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_START1,       0, "Start"        },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERJAMMA_MEDAL,        0, "Chacker"      },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERJAMMA_MAGNET_BTN5,  0, "Medal Left"   },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERJAMMA_HOPPER_BTN2,  0, "Medal Right"  },
   { RETRO_DEVICE_ID_JOYPAD_X,      PERJAMMA_POWER_BUTTON, 0, "Clean Button" },
   { RETRO_DEVICE_ID_JOYPAD_R,      PERJAMMA_DOOR_SWITCH,  0, "Door Open"    },
   { RETRO_DEVICE_ID_JOYPAD_R3,     PERJAMMA_SERVICE,      0, "Reset"        },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERPAD_UP,             0, "Test Up"      },
};

// Yatterman Plus medal entries: one medal per press. PerKeyDown() is repeated
// every frame while a button is held, which would keep the sensor high until the
// game reports a jam.
static bool yatt_medal_held[2];

static KeyConfig_struct stv_key_config[] =
{
   { RETRO_DEVICE_ID_JOYPAD_SELECT, PERJAMMA_COIN1,      0, "Coin"      },
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_START1,     0, "Start"     },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERPAD_UP,           0, "Up"        },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT,  PERPAD_RIGHT,        0, "Right"     },
   { RETRO_DEVICE_ID_JOYPAD_DOWN,   PERPAD_DOWN,         0, "Down"      },
   { RETRO_DEVICE_ID_JOYPAD_LEFT,   PERPAD_LEFT,         0, "Left"      },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERPAD_A,            0, "Button 1"  },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERPAD_B,            0, "Button 2"  },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERPAD_C,            0, "Button 3"  },
   { RETRO_DEVICE_ID_JOYPAD_X,      PERPAD_X,            0, "Button 4"  },
   { RETRO_DEVICE_ID_JOYPAD_SELECT, PERJAMMA_COIN2,      1, "Coin"      },
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_START2,     1, "Start"     },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERJAMMA_P2_UP,      1, "Up"        },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT,  PERJAMMA_P2_RIGHT,   1, "Right"     },
   { RETRO_DEVICE_ID_JOYPAD_DOWN,   PERJAMMA_P2_DOWN,    1, "Down"      },
   { RETRO_DEVICE_ID_JOYPAD_LEFT,   PERJAMMA_P2_LEFT,    1, "Left"      },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERJAMMA_P2_BUTTON1, 1, "Button 1"  },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERJAMMA_P2_BUTTON2, 1, "Button 2"  },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERJAMMA_P2_BUTTON3, 1, "Button 3"  },
   { RETRO_DEVICE_ID_JOYPAD_X,      PERJAMMA_P2_BUTTON4, 1, "Button 4"  },
   /* 3 and 4 player cabinets (ST-V Service Manual p.5): 3 buttons each. */
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_P3_START,     2, "Start"    },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERJAMMA_P3_UP,        2, "Up"       },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT,  PERJAMMA_P3_RIGHT,     2, "Right"    },
   { RETRO_DEVICE_ID_JOYPAD_DOWN,   PERJAMMA_P3_DOWN,      2, "Down"     },
   { RETRO_DEVICE_ID_JOYPAD_LEFT,   PERJAMMA_P3_LEFT,      2, "Left"     },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERJAMMA_P3_BUTTON1,   2, "Button 1" },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERJAMMA_P3_BUTTON2,   2, "Button 2" },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERJAMMA_P3_BUTTON3,   2, "Button 3" },
   { RETRO_DEVICE_ID_JOYPAD_START,  PERJAMMA_P4_START,     3, "Start"    },
   { RETRO_DEVICE_ID_JOYPAD_UP,     PERJAMMA_P4_UP,        3, "Up"       },
   { RETRO_DEVICE_ID_JOYPAD_RIGHT,  PERJAMMA_P4_RIGHT,     3, "Right"    },
   { RETRO_DEVICE_ID_JOYPAD_DOWN,   PERJAMMA_P4_DOWN,      3, "Down"     },
   { RETRO_DEVICE_ID_JOYPAD_LEFT,   PERJAMMA_P4_LEFT,      3, "Left"     },
   { RETRO_DEVICE_ID_JOYPAD_B,      PERJAMMA_P4_BUTTON1,   3, "Button 1" },
   { RETRO_DEVICE_ID_JOYPAD_A,      PERJAMMA_P4_BUTTON2,   3, "Button 2" },
   { RETRO_DEVICE_ID_JOYPAD_Y,      PERJAMMA_P4_BUTTON3,   3, "Button 3" },
};

static KeyConfig_struct* current_key_config = NULL;
static unsigned current_key_config_nb = 0;
static unsigned system_key_config_nb = 0;

static PerMouse_struct* mousebits[12]; /* one per port able to hold a mouse */

/* Saturn keyboard (ID 34h). Key codes: Saturn Technical Bulletin #45, table
   "Meaning of Key Codes" (the keys it does not list: same values as the Qt
   port, port/qt/KeyboardQt.cpp). */
static const struct { unsigned rk; u8 code; } saturn_kb_map[] = {
   { RETROK_F1, 0x05 },
   { RETROK_F2, 0x06 },
   { RETROK_F3, 0x04 },
   { RETROK_F4, 0x0C },
   { RETROK_F5, 0x03 },
   { RETROK_F6, 0x0B },
   { RETROK_F7, 0x83 },
   { RETROK_F8, 0x0A },
   { RETROK_F9, 0x01 },
   { RETROK_F10, 0x09 },
   { RETROK_F11, 0x78 },
   { RETROK_F12, 0x07 },
   { RETROK_TAB, 0x0D },
   { RETROK_ESCAPE, 0x76 },
   { RETROK_a, 0x1C },
   { RETROK_b, 0x32 },
   { RETROK_c, 0x21 },
   { RETROK_d, 0x23 },
   { RETROK_e, 0x24 },
   { RETROK_f, 0x2B },
   { RETROK_g, 0x34 },
   { RETROK_h, 0x33 },
   { RETROK_i, 0x43 },
   { RETROK_j, 0x3B },
   { RETROK_k, 0x42 },
   { RETROK_l, 0x4B },
   { RETROK_m, 0x3A },
   { RETROK_n, 0x31 },
   { RETROK_o, 0x44 },
   { RETROK_p, 0x4D },
   { RETROK_q, 0x15 },
   { RETROK_r, 0x2D },
   { RETROK_s, 0x1B },
   { RETROK_t, 0x2C },
   { RETROK_u, 0x3C },
   { RETROK_v, 0x2A },
   { RETROK_w, 0x1D },
   { RETROK_x, 0x22 },
   { RETROK_y, 0x35 },
   { RETROK_z, 0x1A },
   { RETROK_1, 0x16 },
   { RETROK_2, 0x1E },
   { RETROK_3, 0x26 },
   { RETROK_4, 0x25 },
   { RETROK_5, 0x2E },
   { RETROK_6, 0x36 },
   { RETROK_7, 0x3D },
   { RETROK_8, 0x3E },
   { RETROK_9, 0x46 },
   { RETROK_0, 0x45 },
   { RETROK_SPACE, 0x29 },
   { RETROK_RETURN, 0x5A },
   { RETROK_BACKSPACE, 0x66 },
   { RETROK_MINUS, 0x4E },
   { RETROK_EQUALS, 0x55 },
   { RETROK_LEFTBRACKET, 0x54 },
   { RETROK_RIGHTBRACKET, 0x5B },
   { RETROK_BACKSLASH, 0x5D },
   { RETROK_SEMICOLON, 0x4C },
   { RETROK_QUOTE, 0x52 },
   { RETROK_COMMA, 0x41 },
   { RETROK_PERIOD, 0x49 },
   { RETROK_SLASH, 0x4A },
   { RETROK_BACKQUOTE, 0x0E },
   { RETROK_CAPSLOCK, 0x58 },
   { RETROK_NUMLOCK, 0x77 },
   { RETROK_SCROLLOCK, 0x7E },
   { RETROK_LSHIFT, 0x12 },
   { RETROK_RSHIFT, 0x59 },
   { RETROK_LCTRL, 0x14 },
   { RETROK_RCTRL, 0x18 },
   { RETROK_LALT, 0x11 },
   { RETROK_RALT, 0x17 },
   { RETROK_INSERT, 0x81 },
   { RETROK_DELETE, 0x85 },
   { RETROK_HOME, 0x87 },
   { RETROK_END, 0x88 },
   { RETROK_PAGEUP, 0x8B },
   { RETROK_PAGEDOWN, 0x8C },
   { RETROK_UP, 0x89 },
   { RETROK_DOWN, 0x8A },
   { RETROK_LEFT, 0x86 },
   { RETROK_RIGHT, 0x8D },
   { RETROK_PRINT, 0x84 },
   { RETROK_PAUSE, 0x82 },
};


int PERLIBRETROInit(void)
{
   void *controller;
   uint32_t i, j;

   // always resend descriptors after this
   all_devices_ready = false;

   // ST-V
   if(stv_mode) {
      system_key_config_nb = 0;
      current_key_config_nb = 0;
      // set appropriate key config as game key config
      switch (yabsys.stvInputType)
      {
         case STV6B:
            current_key_config_nb = (sizeof(stv6b_key_config) / sizeof(stv6b_key_config[0]));
            current_key_config = stv6b_key_config;
            break;
         case YATTERMNP:
            current_key_config_nb = (sizeof(yattermnp_key_config) / sizeof(yattermnp_key_config[0]));
            current_key_config = yattermnp_key_config;
            break;
         case STV:
         default:
            current_key_config_nb = (sizeof(stv_key_config) / sizeof(stv_key_config[0]));
            current_key_config = stv_key_config;
            break;
      }
      PerPortReset();
      controller = (void*)PerCabAdd(NULL);
      // set system keys
      if (service_enabled)
      {
         system_key_config_nb = (sizeof(system_key_config) / sizeof(system_key_config[0]));
         for (i = 0; i < system_key_config_nb; i++)
            PerSetKey(system_key_config[i].key, system_key_config[i].key, controller);
      }
      // set game keys
      for (i = 0; i < current_key_config_nb; i++)
         PerSetKey(current_key_config[i].key, current_key_config[i].key, controller);
      /* 6-button and Yatterman cabinets are 2 player ones: their tables
         stop at player 2. */
      players = (yabsys.stvInputType == STV6B || yabsys.stvInputType == YATTERMNP) ? 2 : 4;
      return 0;
   }

   PortData_struct* portdata = NULL;

   /* Multitap: 6 pads on its port. Port 1 only: pads 1-6 on port 1,
      pad 7 on port 2. Port 2 only: pad 1 on port 1, pads 2-7 on port 2.
      Before, players was only set when both multitaps were on or both off:
      with one multitap it kept 7 or the previous value (12), and with the
      multitap on port 2 alone the 6 pads went to port 1. */
   if (multitap[0] && multitap[1])
      players = 12;
   else if (multitap[0] || multitap[1])
      players = 7;
   else
      players = 2;

   PerPortReset();
   PerKeyboardHostReleaseAll();
   memset(mousebits, 0, sizeof(mousebits));

   /* The port shows a multitap (status 16h, empty connectors FFh) even
      with a single pad, like the Qt port's "Multitap" checkbox. */
   if (multitap[0]) PerMultitapAdd(&PORTDATA1);
   if (multitap[1]) PerMultitapAdd(&PORTDATA2);

   for(i = 0; i < players; i++)
   {
      if (multitap[0])
         portdata = (i < 6) ? &PORTDATA1 : &PORTDATA2;
      else
         portdata = (i == 0) ? &PORTDATA1 : &PORTDATA2;

      switch(pad_type[i])
      {
         case RETRO_DEVICE_NONE:
            controller = NULL;
            break;
         case RETRO_DEVICE_3DPAD:
            controller = (void*)Per3DPadAdd(portdata);
            for(j = PERPAD_UP; j <= PERPAD_Z; j++)
               PerSetKey((i << 8) + j, j, controller);
            for(j = PERANALOG_AXIS1; j <= PERANALOG_AXIS7; j++)
               PerSetKey((i << 8) + j, j, controller);
            break;
         case RETRO_DEVICE_WHEEL:
            controller = (void*)PerWheelAdd(portdata);
            for(j = PERPAD_UP; j <= PERPAD_Z; j++)
               PerSetKey((i << 8) + j, j, controller);
            PerSetKey((i << 8) + PERANALOG_AXIS1, PERANALOG_AXIS1, controller);
            break;
         case RETRO_DEVICE_MOUSE:
            mousebits[i] = PerMouseAdd(portdata);
            if (mousebits[i])
               for(j = PERMOUSE_LEFT; j <= PERMOUSE_START; j++)
                  PerSetKey((i << 8) + j, j, mousebits[i]);
            break;
         case RETRO_DEVICE_KEYBOARD:
            PerKeyboardAdd(portdata);
            break;
         case RETRO_DEVICE_JOYPAD:
         default:
            controller = (void*)PerPadAdd(portdata);
            for(j = PERPAD_UP; j <= PERPAD_Z; j++)
               PerSetKey((i << 8) + j, j, controller);
            break;
      }
   }

   return 0;
}

static int input_state_cb_wrapper(unsigned port, unsigned device, unsigned index, unsigned id)
{
   if (libretro_supports_bitmasks && device == RETRO_DEVICE_JOYPAD)
   {
      if (libretro_input_bitmask[port] == -1)
         libretro_input_bitmask[port] = input_state_cb(port, RETRO_DEVICE_JOYPAD, index, RETRO_DEVICE_ID_JOYPAD_MASK);
      return (libretro_input_bitmask[port] & (1 << id));
   }
   else
      return input_state_cb(port, device, index, id);
}

static int update_inputs(void)
{
   unsigned i;

   input_poll_cb();

   if (stv_mode)
   {
      for (i = 0; i < players; i++)
         libretro_input_bitmask[i] = -1;

      // poll system keys
      if (service_enabled)
      {
         for (i = 0; i < system_key_config_nb; i++)
         {
            if (input_state_cb_wrapper(system_key_config[i].player, RETRO_DEVICE_JOYPAD, 0, system_key_config[i].id))
               PerKeyDown(system_key_config[i].key);
            else
               PerKeyUp(system_key_config[i].key);
         }
      }
      // poll game keys
      for (i = 0; i < current_key_config_nb; i++)
      {
         const unsigned key = current_key_config[i].key;
         const bool down = input_state_cb_wrapper(current_key_config[i].player, RETRO_DEVICE_JOYPAD, 0, current_key_config[i].id) != 0;
         if (yabsys.stvInputType == YATTERMNP && (key == PERJAMMA_HOPPER_BTN2 || key == PERJAMMA_MAGNET_BTN5))
         {
            const int side = (key == PERJAMMA_HOPPER_BTN2) ? 0 : 1;
            const bool pressed = down && !yatt_medal_held[side];
            yatt_medal_held[side] = down;
            if (down && !pressed)
               continue;
         }
         if (down)
            PerKeyDown(key);
         else
            PerKeyUp(key);
      }
   }
   else
   {
      for (i = 0; i < players; i++)
      {
         libretro_input_bitmask[i] = -1;
         int analog_left_x = 0;
         int analog_left_y = 0;
         uint16_t l_trigger, r_trigger;

         switch(pad_type[i])
         {
            case RETRO_DEVICE_3DPAD:

               analog_left_y = input_state_cb_wrapper(i, RETRO_DEVICE_ANALOG,
                     RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);

               PerAxisValue((i << 8) + PERANALOG_AXIS2, (u8)((analog_left_y + 0x8000) >> 8));

               // analog triggers
               l_trigger = input_state_cb_wrapper( i, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_BUTTON, RETRO_DEVICE_ID_JOYPAD_L2 );
               r_trigger = input_state_cb_wrapper( i, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_BUTTON, RETRO_DEVICE_ID_JOYPAD_R2 );

               // if no analog trigger support, use digital
               if (l_trigger == 0)
                  l_trigger = input_state_cb_wrapper( i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2 ) ? 0x7FFF : 0;
               if (r_trigger == 0)
                  r_trigger = input_state_cb_wrapper( i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2 ) ? 0x7FFF : 0;

               PerAxisValue((i << 8) + PERANALOG_AXIS3, (u8)((r_trigger > 0 ? r_trigger + 0x8000 : 0) >> 8));
               PerAxisValue((i << 8) + PERANALOG_AXIS4, (u8)((l_trigger > 0 ? l_trigger + 0x8000 : 0) >> 8));

            case RETRO_DEVICE_WHEEL:

               analog_left_x = input_state_cb_wrapper(i, RETRO_DEVICE_ANALOG,
                     RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);

               PerAxisValue((i << 8) + PERANALOG_AXIS1, (u8)((analog_left_x + 0x8000) >> 8));

            case RETRO_DEVICE_JOYPAD:

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP))
                  PerKeyDown((i << 8) + PERPAD_UP);
               else
                  PerKeyUp((i << 8) + PERPAD_UP);
               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN))
                  PerKeyDown((i << 8) + PERPAD_DOWN);
               else
                  PerKeyUp((i << 8) + PERPAD_DOWN);
               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT))
                  PerKeyDown((i << 8) + PERPAD_LEFT);
               else
                  PerKeyUp((i << 8) + PERPAD_LEFT);
               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT))
                  PerKeyDown((i << 8) + PERPAD_RIGHT);
               else
                  PerKeyUp((i << 8) + PERPAD_RIGHT);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y))
                  PerKeyDown((i << 8) + PERPAD_X);
               else
                  PerKeyUp((i << 8) + PERPAD_X);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B))
                  PerKeyDown((i << 8) + PERPAD_A);
               else
                  PerKeyUp((i << 8) + PERPAD_A);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A))
                  PerKeyDown((i << 8) + PERPAD_B);
               else
                  PerKeyUp((i << 8) + PERPAD_B);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X))
                  PerKeyDown((i << 8) + PERPAD_Y);
               else
                  PerKeyUp((i << 8) + PERPAD_Y);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R))
                  PerKeyDown((i << 8) + PERPAD_C);
               else
                  PerKeyUp((i << 8) + PERPAD_C);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L))
                  PerKeyDown((i << 8) + PERPAD_Z);
               else
                  PerKeyUp((i << 8) + PERPAD_Z);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START))
                  PerKeyDown((i << 8) + PERPAD_START);
               else
                  PerKeyUp((i << 8) + PERPAD_START);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2))
                  PerKeyDown((i << 8) + PERPAD_LEFT_TRIGGER);
               else
                  PerKeyUp((i << 8) + PERPAD_LEFT_TRIGGER);

               if (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2))
                  PerKeyDown((i << 8) + PERPAD_RIGHT_TRIGGER);
               else
                  PerKeyUp((i << 8) + PERPAD_RIGHT_TRIGGER);
               break;

            case RETRO_DEVICE_MOUSE:

               (input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT) ? PerKeyDown((i << 8) + PERMOUSE_LEFT) : PerKeyUp((i << 8) + PERMOUSE_LEFT));
               (input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_MIDDLE) ? PerKeyDown((i << 8) + PERMOUSE_MIDDLE) : PerKeyUp((i << 8) + PERMOUSE_MIDDLE));
               (input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT) ? PerKeyDown((i << 8) + PERMOUSE_RIGHT) : PerKeyUp((i << 8) + PERMOUSE_RIGHT));
               // there are some issues with libretro's mouse button 4 & 5 ?
               // let's also use joypad's start for safety
               (input_state_cb_wrapper(i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START) || input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_BUTTON_4) || input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_BUTTON_5) ? PerKeyDown((i << 8) + PERMOUSE_START) : PerKeyUp((i << 8) + PERMOUSE_START));

               s32 dispx = input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X);
               s32 dispy = input_state_cb_wrapper(i, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y);
               if (mousebits[i])
                  PerMouseMove(mousebits[i], dispx, -dispy);
               break;

            case RETRO_DEVICE_KEYBOARD:
            {
               /* In RetroArch, "Game Focus" keeps the hotkeys out of the way. */
               unsigned k;
               for (k = 0; k < sizeof(saturn_kb_map) / sizeof(saturn_kb_map[0]); k++)
               {
                  if (input_state_cb(i, RETRO_DEVICE_KEYBOARD, 0, saturn_kb_map[k].rk))
                     PerKeyboardHostKeyDown(saturn_kb_map[k].code);
                  else
                     PerKeyboardHostKeyUp(saturn_kb_map[k].code);
               }
               break;
            }

            default:
               break;
         }
      }
   }

   return 0;
}

static int PERLIBRETROHandleEvents(void)
{
   return update_inputs();
}

void PERLIBRETRODeInit(void) {}

void PERLIBRETRONothing(void) {}

u32 PERLIBRETROScan(u32 flags) { return 0;}

void PERLIBRETROKeyName(u32 key, char *name, int size) {}

PerInterface_struct PERLIBRETROJoy = {
    PERCORE_LIBRETRO,
    "Libretro Input Interface",
    PERLIBRETROInit,
    PERLIBRETRODeInit,
    PERLIBRETROHandleEvents,
    PERLIBRETROScan,
    0,
    PERLIBRETRONothing,
    PERLIBRETROKeyName,
    NULL /* onKeyEvent: keyboard events come from update_inputs() */
};

// SNDLIBRETRO
#define SNDCORE_LIBRETRO   11
#define SAMPLERATE         44100

/* The SCSP hands its samples over from the sound thread (ScspExecAsync() in
   scsp.c runs in ScspAsynMainCpu), while the libretro audio callback may
   only be used from retro_run(). The samples are stored here, under a
   mutex, and retro_run() passes them to the frontend once YabauseExec() has
   returned. The core produces exactly 44100 samples per emulated second
   (882 per PAL frame, 735 or 736 per 59.94 Hz NTSC frame), the buffer holds
   a little more than 8 frames. */
#define SND_RING_FRAMES    8192

static s16 snd_ring[SND_RING_FRAMES * 2];
static u32 snd_ring_read;
static u32 snd_ring_count;
static YabMutex *snd_ring_mutex = NULL;
static s16 snd_out[SND_RING_FRAMES * 2];

static void snd_ring_clear(void)
{
   if (snd_ring_mutex) YabThreadLock(snd_ring_mutex);
   snd_ring_read = 0;
   snd_ring_count = 0;
   if (snd_ring_mutex) YabThreadUnLock(snd_ring_mutex);
}

static int SNDLIBRETROInit(void)
{
   if (snd_ring_mutex == NULL)
      snd_ring_mutex = YabThreadCreateMutex();
   if (snd_ring_mutex == NULL)
      return -1;
   snd_ring_clear();
   return 0;
}

static void SNDLIBRETRODeInit(void)
{
   snd_ring_clear();
}

static int SNDLIBRETROReset(void)
{
   snd_ring_clear();
   return 0;
}

static int SNDLIBRETROChangeVideoFormat(int vertfreq)
{
   (void)vertfreq;
   return 0;
}

static INLINE s16 snd_clamp(s32 v)
{
   if (v > 0x7FFF) return 0x7FFF;
   if (v < -0x8000) return -0x8000;
   return (s16)v;
}

/* Sound thread */
static void SNDLIBRETROUpdateAudio(u32 *leftchanbuffer, u32 *rightchanbuffer, u32 num_samples)
{
   u32 i;
   if (snd_ring_mutex == NULL)
      return;
   YabThreadLock(snd_ring_mutex);
   for (i = 0; i < num_samples; i++)
   {
      u32 pos;
      if (snd_ring_count >= SND_RING_FRAMES)
      {
         /* frontend not draining (should not happen): drop the oldest */
         snd_ring_read = (snd_ring_read + 1) % SND_RING_FRAMES;
         snd_ring_count--;
      }
      pos = (snd_ring_read + snd_ring_count) % SND_RING_FRAMES;
      snd_ring[pos * 2]     = snd_clamp((s32)leftchanbuffer[i]);
      snd_ring[pos * 2 + 1] = snd_clamp((s32)rightchanbuffer[i]);
      snd_ring_count++;
   }
   YabThreadUnLock(snd_ring_mutex);
}

static u32 SNDLIBRETROGetAudioSpace(void)
{
   u32 space;
   if (snd_ring_mutex == NULL)
      return 0;
   YabThreadLock(snd_ring_mutex);
   space = SND_RING_FRAMES - snd_ring_count;
   YabThreadUnLock(snd_ring_mutex);
   /* never report a full buffer: the SCSP would keep the samples and send
      them late, UpdateAudio() drops the oldest ones instead */
   return space ? space : SND_RING_FRAMES;
}

/* retro_run() thread */
static void snd_flush_to_frontend(void)
{
   u32 count, first, i;
   if (snd_ring_mutex == NULL || audio_batch_cb == NULL)
      return;
   YabThreadLock(snd_ring_mutex);
   count = snd_ring_count;
   first = snd_ring_read;
   for (i = 0; i < count; i++)
   {
      u32 pos = (first + i) % SND_RING_FRAMES;
      snd_out[i * 2]     = snd_ring[pos * 2];
      snd_out[i * 2 + 1] = snd_ring[pos * 2 + 1];
   }
   snd_ring_read = (snd_ring_read + count) % SND_RING_FRAMES;
   snd_ring_count = 0;
   YabThreadUnLock(snd_ring_mutex);

   i = 0;
   while (i < count)
   {
      size_t done = audio_batch_cb(&snd_out[i * 2], count - i);
      if (done == 0)
         break;
      i += (u32)done;
   }
}

static void SNDLIBRETROMuteAudio(void) {}

static void SNDLIBRETROUnMuteAudio(void) {}

static void SNDLIBRETROSetVolume(int volume) { (void)volume; }

SoundInterface_struct SNDLIBRETRO = {
    SNDCORE_LIBRETRO,
    "Libretro Sound Interface",
    SNDLIBRETROInit,
    SNDLIBRETRODeInit,
    SNDLIBRETROReset,
    SNDLIBRETROChangeVideoFormat,
    SNDLIBRETROUpdateAudio,
    SNDLIBRETROGetAudioSpace,
    SNDLIBRETROMuteAudio,
    SNDLIBRETROUnMuteAudio,
    SNDLIBRETROSetVolume
};

M68K_struct *M68KCoreList[] = {
    &M68KDummy,
    &M68KMusashi,
    NULL
};

SH2Interface_struct *SH2CoreList[] = {
    &SH2KronosInterpreter,
    &SH2KronosDebugInterpreter,
    NULL
};

PerInterface_struct *PERCoreList[] = {
    &PERDummy,
    &PERLIBRETROJoy,
    NULL
};

CDInterface *CDCoreList[] = {
    &DummyCD,
    &ISOCD,
    NULL
};

SoundInterface_struct *SNDCoreList[] = {
    &SNDDummy,
    &SNDLIBRETRO,
    NULL
};

VideoInterface_struct *VIDCoreList[] = {
    &VIDCS,
    NULL
};

#pragma mark Yabause Callbacks

static void set_variable_visibility(void)
{
   struct retro_core_option_display option_display;

   // Hide settings specific to ST-V
   option_display.visible = stv_mode;
   option_display.key = "kronos_service_enabled";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);
   option_display.key = "kronos_stv_favorite_region";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);

   // Hide settings specific to compute shaders
   option_display.visible = 1;
   option_display.key = "kronos_videocoretype";
   environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &option_display);
}

void YuiMsg(const char *format, ...)
{
  char buf[512];
  va_list arglist;
  if (!log_cb)
    return;
  va_start( arglist, format );
  vsnprintf(buf, sizeof(buf), format, arglist);
  va_end( arglist );
  /* buf may contain '%' (paths, messages): never pass it as the format */
  log_cb(RETRO_LOG_INFO, "%s", buf);
}

void YuiErrorMsg(const char *string)
{
   if (log_cb)
      log_cb(RETRO_LOG_ERROR, "Yabause: %s\n", string);
}

static int first_ctx_reset = 1;

int YuiUseOGLOnThisThread(void)
{
  return glsm_ctl(GLSM_CTL_STATE_BIND, NULL);
}

int YuiRevokeOGLOnThisThread(void)
{
  return glsm_ctl(GLSM_CTL_STATE_UNBIND, NULL);
}

int YuiGetFB(void)
{
  return (int)hw_render.get_current_framebuffer();
}

void retro_reinit_av_info(void)
{
    struct retro_system_av_info av_info;
    /* SET_GEOMETRY does not pass the timing: keep reported_region as the
       region of the timing the frontend really has */
    av_info_geometry_only = true;
    retro_get_system_av_info(&av_info);
    av_info_geometry_only = false;
    environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &av_info);
}

void YuiSwapBuffers(void)
{
   int prev_game_width;
   /* Video callbacks are only allowed inside retro_run(). Loading a state
      (YabLoadStateBuffer(), called from retro_unserialize()) swaps twice:
      those calls used to reach the frontend outside retro_run() and left
      frame_expected at -2, so the next frames were presented two at a time
      or not at all. */
   if (!in_retro_run)
      return;
   prev_game_width = game_width;
   int prev_game_height = game_height;
   /* size of what the last blit drew (larger than the composed frame when
      a filter is selected, see YuiGetOutputSize) */
   game_width = (out_width > 0) ? out_width : _Ygl->width;
   game_height = (out_height > 0) ? out_height : _Ygl->height;
   if (resolution_need_update || (prev_game_width != game_width) || (prev_game_height != game_height)) {
     retro_reinit_av_info();
   }
   frame_expected--;
   /* a second swap in the same run must not borrow from the next run */
   if (frame_expected < 0)
      frame_expected = 0;
   video_cb(RETRO_HW_FRAME_BUFFER_VALID, game_width, game_height, 0);
}

/* Called by VIDCSRender() (yglcs.c) before the final blit, with the size of
   the composed frame. The filters that draw a pattern on the output (CRT
   mask, scanlines, FXAA, Lanczos...) and the upscalers (HQ4x, xBRZ, FSR...)
   need an output larger than the composed frame: it is then multiplied by
   the largest integer factor that fits in the frontend framebuffer
   (max_width x max_height of the AV info). No filter, or one of the
   deinterlacing filters alone (ids 3-5 and 13-15, they work at the frame
   size):
   the output keeps the frame size. */
void YuiGetOutputSize(int *w, int *h)
{
   int k = 1;
   int filter_scales = (video_filter_type != AA_NONE) &&
                       (video_filter_type != AA_ADAPTATIVE_FILTER) &&
                       (video_filter_type != AA_ADAPTATIVE_DEBUG_FILTER) &&
                       (video_filter_type != AA_BOB_FILTER) &&
                       (video_filter_type != AA_DEINT_BLEND) &&
                       (video_filter_type != AA_DEINT_BOB_SMOOTH) &&
                       (video_filter_type != AA_DEINT_ADAPTIVE_FIELD);

   if ((filter_scales || (upscale_filter_type != UP_NONE)) && (*w > 0) && (*h > 0))
   {
      k = window_width / *w;
      if (window_height / *h < k)
         k = window_height / *h;
      if (k < 1)
         k = 1;
   }
   *w *= k;
   *h *= k;
   out_width = *w;
   out_height = *h;
}

void YuiEndOfFrame(void)
{
   /* The frame composed at V-blank IN is presented once the GPU has finished
      it: YglCheckFBSwitch() polls the fence during the V-blank lines and
      swaps when it is signalled. When it was not signalled yet at the end of
      the emulated frame, the swap happened in the next retro_run(), in
      VIDCSVdp2Draw(), followed by that run's own swap: two video callbacks
      in one run and none in the previous one (frame pacing judder). Wait for
      the fence here, so each retro_run() presents its own frame. */
   if (frame_expected > 0 && _Ygl != NULL && _Ygl->sync != 0)
      YglCheckFBSwitch(1);
   if (frame_expected > 0) {
      video_cb(NULL, game_width, game_height, 0);
      frame_expected--;
   }
}

static void init_cheevos(void)
{
   bool cheevos_supported                  = true;
   struct retro_memory_map mmaps           = {0};
   struct retro_memory_descriptor descs[2] =
   {
      { RETRO_MEMDESC_SYSTEM_RAM, LowWram,  0, 0x0200000, 0, 0, 0x100000, "LowWram"  },
      { RETRO_MEMDESC_SYSTEM_RAM, HighWram, 0, 0x6000000, 0, 0, 0x100000, "HighWram" },
   };

   mmaps.descriptors     = descs;
   mmaps.num_descriptors = sizeof(descs) / sizeof(*descs);

   environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &mmaps);
   environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &cheevos_supported);
}

static void context_reset(void)
{
   glsm_ctl(GLSM_CTL_STATE_CONTEXT_RESET, NULL);
   glsm_ctl(GLSM_CTL_STATE_SETUP, NULL);
   if (first_ctx_reset == 1)
   {
      first_ctx_reset = 0;
      YabauseInit(&yinit);
      /* ST-V Yatterman Plus sound compatibility (only acts on that game) */
      ScspSetYatterCompat(1);
      init_cheevos();
      if (g_videoformattype != -1)
         YabauseSetVideoFormat(g_videoformattype);
      OSDChangeCore(OSDCORE_DUMMY);
   }
   else
   {
      if (VIDCore) VIDCore->Init();
      retro_reinit_av_info();
   }
   if (VIDCore) VIDCore->Resize(0, 0, window_width, window_height, 0);
   game_width = _Ygl->width;
   game_height = _Ygl->height;
   set_variable_visibility();
   // Resolution is now known, let's tell retroarch to refresh geometry
   resolution_need_update = true;
   rendering_started = true;
}

static void context_destroy(void)
{
   if (VIDCore) VIDCore->DeInit();
   rendering_started = false;
   glsm_ctl(GLSM_CTL_STATE_CONTEXT_DESTROY, NULL);
}

static bool try_init_context(u32 context_type)
{
   glsm_ctx_params_t params = {0};
   params.context_reset = context_reset;
   params.context_destroy = context_destroy;
   params.environ_cb = environ_cb;
   params.stencil = true;
   params.context_type = context_type;
   switch (context_type)
   {
      case RETRO_HW_CONTEXT_OPENGL_CORE:
         // minimum requirements to run is opengl 4.3 (RA will try to use highest version available anyway)
         params.major = 4;
         params.minor = 3;
         if (glsm_ctl(GLSM_CTL_STATE_CONTEXT_INIT, &params))
            return true;
         break;
   }
   return false;
}

static bool init_hw_context(void)
{
   u32 preferred_context;
   bool found_context = false;
   if (!environ_cb(RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER, &preferred_context))
      preferred_context = RETRO_HW_CONTEXT_DUMMY;
   // always requests a gl core context, because mesa will always fail giving a gl compat context above 3.0
   //if (preferred_context == RETRO_HW_CONTEXT_OPENGL || preferred_context == RETRO_HW_CONTEXT_OPENGL_CORE || preferred_context == RETRO_HW_CONTEXT_DUMMY)
      found_context = try_init_context(RETRO_HW_CONTEXT_OPENGL_CORE);
   if (!found_context)
      log_cb(RETRO_LOG_ERROR, "Failed retrieving a glcore 4.3 context, make sure your GPU has the minimum requirements and RetroArch is set properly\n");
   return found_context;
}

/************************************
 * libretro implementation
 ************************************/

static struct retro_system_av_info g_av_info;

void retro_get_system_info(struct retro_system_info *info)
{
   memset(info, 0, sizeof(*info));
   info->library_name     = "Kronos";
#ifndef GIT_VERSION
#define GIT_VERSION ""
#endif
   info->library_version  = "v" VERSION GIT_VERSION;
   info->need_fullpath    = true;
   info->block_extract    = true;
   info->valid_extensions = "cue|iso|mds|ccd|zip|chd|m3u";
}

void check_variables(void)
{
   struct retro_variable var;

   var.key = "kronos_force_hle_bios";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0 && hle_bios_force)
         hle_bios_force = false;
      else if (strcmp(var.value, "enabled") == 0 && !hle_bios_force)
         hle_bios_force = true;
   }

   var.key = "kronos_videoformattype";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "NTSC") == 0)
         g_videoformattype = VIDEOFORMATTYPE_NTSC;
      else if (strcmp(var.value, "PAL") == 0)
         g_videoformattype = VIDEOFORMATTYPE_PAL;
      else
         g_videoformattype = -1;
   }

   var.key = "kronos_skipframe";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "0") == 0)
         g_skipframe = 0;
      else if (strcmp(var.value, "1") == 0)
         g_skipframe = 1;
      else if (strcmp(var.value, "2") == 0)
         g_skipframe = 2;
      else if (strcmp(var.value, "3") == 0)
         g_skipframe = 3;
      else if (strcmp(var.value, "4") == 0)
         g_skipframe = 4;
      else if (strcmp(var.value, "5") == 0)
         g_skipframe = 5;
   }

#ifdef USE_CACHE
   var.key = "kronos_usecache";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         g_usecache = 0;
      else if (strcmp(var.value, "enabled") == 0)
         g_usecache = 1;
   }
#endif

   var.key = "kronos_sh2_timing";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      g_sh2_fast_timing = (strcmp(var.value, "fast") == 0);

   var.key = "kronos_force_hle_bios";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0 && hle_bios_force)
         hle_bios_force = false;
      else if (strcmp(var.value, "enabled") == 0 && !hle_bios_force)
         hle_bios_force = true;
   }

   var.key = "kronos_use_beetle_saves";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         use_beetle_saves = 0;
      else if (strcmp(var.value, "enabled") == 0)
         use_beetle_saves = 1;
   }

   var.key = "kronos_addon_cartridge";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "none") == 0)
         addon_cart_type = CART_NONE;
      else if (strcmp(var.value, "1M_extended_ram") == 0)
         addon_cart_type = CART_DRAM8MBIT;
      else if (strcmp(var.value, "4M_extended_ram") == 0 )
         addon_cart_type = CART_DRAM32MBIT;
      else if (strcmp(var.value, "16M_extended_ram") == 0 )
         addon_cart_type = CART_DRAM128MBIT;
      else if (strcmp(var.value, "512K_backup_ram") == 0)
         addon_cart_type = CART_BACKUPRAM4MBIT;
      else if (strcmp(var.value, "1M_backup_ram") == 0)
         addon_cart_type = CART_BACKUPRAM8MBIT;
      else if (strcmp(var.value, "2M_backup_ram") == 0)
         addon_cart_type = CART_BACKUPRAM16MBIT;
      else if (strcmp(var.value, "4M_backup_ram") == 0)
         addon_cart_type = CART_BACKUPRAM32MBIT;
      else if (strcmp(var.value, "netlink") == 0)
         addon_cart_type = CART_NETLINK;
   }

   var.key = "kronos_netlink_port";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      snprintf(netlink_port, sizeof(netlink_port), "%s", var.value);

   var.key = "kronos_mpeg_card";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "enabled") == 0)
         mpeg_card_mode = MPEG_CARD_ENABLED;
      else if (strcmp(var.value, "disabled") == 0)
         mpeg_card_mode = MPEG_CARD_DISABLED;
      else
         mpeg_card_mode = MPEG_CARD_AUTO;
   }

   var.key = "kronos_multitap_port1";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         multitap[0] = 0;
      else if (strcmp(var.value, "enabled") == 0)
         multitap[0] = 1;
   }

   var.key = "kronos_multitap_port2";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         multitap[1] = 0;
      else if (strcmp(var.value, "enabled") == 0)
         multitap[1] = 1;
   }

   var.key = "kronos_resolution_mode";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "original") == 0)
         resolution_mode = RES_ORIGINAL;
      else if (strcmp(var.value, "2X") == 0)
         resolution_mode = RES_2X;
      else if (strcmp(var.value, "4X") == 0)
         resolution_mode = RES_4X;
      else if (strcmp(var.value, "8X") == 0)
         resolution_mode = RES_NATIVE;
   }

   var.key = "kronos_force_downsampling";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         force_downsampling = 0;
      else if (strcmp(var.value, "enabled") == 0)
         force_downsampling = 1;
   }

   var.key = "kronos_audio_gain";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
      ScspSetVolume(atoi(var.value));

   var.key = "kronos_meshmode";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         mesh_mode = ORIGINAL_MESH;
      else if (strcmp(var.value, "enabled") == 0)
         mesh_mode = IMPROVED_MESH;
   }

   var.key = "kronos_bandingmode";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         banding_mode = ORIGINAL_BANDING;
      else if (strcmp(var.value, "enabled") == 0)
         banding_mode = IMPROVED_BANDING;
   }

   var.key = "kronos_video_filter_type";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      video_filter_type = atoi(var.value);
   }

   var.key = "kronos_upscale_filter";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      upscale_filter_type = atoi(var.value);
   }

   var.key = "kronos_wireframe_mode";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "disabled") == 0)
         wireframe_mode = 0;
      else if (strcmp(var.value, "enabled") == 0)
         wireframe_mode = 1;
   }

   var.key = "kronos_service_enabled";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "enabled") == 0)
         service_enabled = true;
      else
         service_enabled = false;
   }

   var.key = "kronos_stv_favorite_region";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "EU") == 0)
         stv_favorite_region = STV_REGION_EU;
      else if (strcmp(var.value, "US") == 0)
         stv_favorite_region = STV_REGION_US;
      else if (strcmp(var.value, "JP") == 0)
         stv_favorite_region = STV_REGION_JP;
      else if (strcmp(var.value, "TW") == 0)
         stv_favorite_region = STV_REGION_TW;
   }
   set_variable_visibility();

   var.key = "kronos_language_id";
   var.value = NULL;
   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
   {
      if (strcmp(var.value, "English") == 0)
         language_id = LANGUAGE_ENGLISH;
      else if (strcmp(var.value, "German") == 0)
         language_id = LANGUAGE_GERMAN;
      else if (strcmp(var.value, "French") == 0)
         language_id = LANGUAGE_FRENCH;
      else if (strcmp(var.value, "Spanish") == 0)
         language_id = LANGUAGE_SPANISH;
      else if (strcmp(var.value, "Italian") == 0)
         language_id = LANGUAGE_ITALIAN;
      else if (strcmp(var.value, "Japanese") == 0)
         language_id = LANGUAGE_JAPANESE;
   }
}

static void set_descriptors(void)
{
   int nb_descriptors = ((stv_mode?(system_key_config_nb+current_key_config_nb):(17*players))+1);
   struct retro_input_descriptor *input_descriptors = (struct retro_input_descriptor*)calloc(nb_descriptors, sizeof(struct retro_input_descriptor));

   if(stv_mode)
   {
      unsigned j = 0;
      if (service_enabled)
      {
         for (unsigned i = 0; i < system_key_config_nb; i++)
            input_descriptors[j++] = (struct retro_input_descriptor){ system_key_config[i].player, RETRO_DEVICE_JOYPAD, 0, system_key_config[i].id, system_key_config[i].description };
      }
      for (unsigned i = 0; i < current_key_config_nb; i++)
         input_descriptors[j++] = (struct retro_input_descriptor){ current_key_config[i].player, RETRO_DEVICE_JOYPAD, 0, current_key_config[i].id, current_key_config[i].description };
      input_descriptors[j].description = NULL;
   }
   else
   {
      unsigned j = 0;
      for (unsigned i = 0; i < players; i++)
      {
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "D-Pad Left" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "D-Pad Up" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "D-Pad Down" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "A" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "B" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R,     "C" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y,     "X" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,     "Y" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L,     "Z" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2,    "L" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2,    "R" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X,  "Analog X" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y,  "Analog Y" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Analog X (Right)" };
         input_descriptors[j++] = (struct retro_input_descriptor){ i, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Analog Y (Right)" };
      }
      input_descriptors[j].description = NULL;
   }
   environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, input_descriptors);
   free(input_descriptors);
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
   memset(info, 0, sizeof(*info));

   if(initial_resolution_mode == 0)
   {
      // Get the initial resolution mode at start
      // It will be the resolution_mode limit until the core is restarted
      initial_resolution_mode = resolution_mode;
      switch(resolution_mode)
      {
         case RES_ORIGINAL:
         case RES_SD:
         case RES_1X:
            window_width = 1280;
            window_height = 720;
            break;
         case RES_2X:
            window_width = 1920;
            window_height = 1080;
            break;
         case RES_4X:
            window_width = 3840;
            window_height = 2160;
            break;
         case RES_NATIVE:
            window_width = 7680;
            window_height = 4320;
            break;
      }
   }

   int base_width = (force_downsampling && rendering_started ? _Ygl->rwidth : game_width);
   int base_height = (force_downsampling && rendering_started ? _Ygl->rheight : game_height);

   /* Same rate as the core (yabause.c frameRateNum/frameRateDen): NTSC
      60000/1001 Hz, PAL 50 Hz. The SCSP gives 44100 samples per emulated
      second at that rate. */
   if (!av_info_geometry_only)
      reported_region          = retro_get_region();
   info->timing.fps            = (retro_get_region() == RETRO_REGION_NTSC ? (60000.0 / 1001.0) : 50.0);
   info->timing.sample_rate    = SAMPLERATE;
   info->geometry.base_width   = base_width;
   info->geometry.base_height  = base_height;
   info->geometry.max_width    = window_width; //OpenGL surface
   info->geometry.max_height   = window_height;
   info->geometry.aspect_ratio = 4.0f / 3.0f;
   if(yabsys.isRotated == 1)
   {
      environ_cb(RETRO_ENVIRONMENT_SET_ROTATION, &yabsys.isRotated);
      info->geometry.aspect_ratio = 1.0f / info->geometry.aspect_ratio;
   }
   resolution_need_update = false;
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
   if (port >= sizeof(pad_type) / sizeof(pad_type[0]))
      return;
   if((unsigned)pad_type[port] != device)
   {
      pad_type[port] = device;
      if(PERCore)
         PERCore->Init();
      // When all devices are set, we can send input descriptors
      if (all_devices_ready)
         set_descriptors();
   }
}

static struct frame_savestate_t
{
   void *buffer;
   size_t size;
   int error;
} frame_savestate = { NULL, 0, 0};

static void frame_savestate_reset(void) {
   if (frame_savestate.buffer != NULL) {
      free(frame_savestate.buffer);
      frame_savestate.buffer = NULL;
   }
   frame_savestate.size = 0;
   frame_savestate.error = 0;
}

/* The frontend expects the announced size to be a maximum: it is fixed at the
   first request, with a margin for blocks of variable length. */
#define STATE_MARGIN 0x10000
static size_t state_max_size = 0;

static int frame_savestate_store(void) {
   /* Always rebuild the state: a buffer kept from an earlier call
      (retro_serialize_size without retro_serialize) held an old frame. */
   frame_savestate_reset();
   /* Light state: no screenshot, its size depends on the output resolution. */
   MovieStateSetLight(1);
   frame_savestate.error = YabSaveStateBuffer(&frame_savestate.buffer, &frame_savestate.size);
   MovieStateSetLight(0);
   return frame_savestate.error;
}

size_t retro_serialize_size(void)
{
   // Disabling savestates until they are safe
   if (!rendering_started)
      return 0;

   if (state_max_size == 0) {
      if (frame_savestate_store() == 0)
         state_max_size = frame_savestate.size + STATE_MARGIN;
      frame_savestate_reset();
   }

   return state_max_size;
}

bool retro_serialize(void *data, size_t size)
{
   bool ok = false;

   // Disabling savestates until they are safe
   if (!rendering_started || data == NULL)
      return false;

   if (frame_savestate_store() == 0 && frame_savestate.buffer != NULL &&
       frame_savestate.size <= size) {
      /* Never read past the state produced; the rest is zero filled. */
      memcpy(data, frame_savestate.buffer, frame_savestate.size);
      memset((u8 *)data + frame_savestate.size, 0, size - frame_savestate.size);
      ok = true;
   }

   frame_savestate_reset();

   return ok;
}

bool retro_unserialize(const void *data, size_t size)
{
   // Disabling savestates until they are safe
   if (!rendering_started || data == NULL)
      return false;

   frame_savestate_reset();
   MovieStateSetLight(1);
   int error = YabLoadStateBuffer(data, size);
   MovieStateSetLight(0);
   if (VIDCore) VIDCore->Resize(0, 0, window_width, window_height, 0);

   return !error;
}

void retro_cheat_reset(void)
{
   CheatClearCodes();
}

void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
   if (!enabled || code == NULL)
      return;

   if (CheatAddARCode(code) != 0 && log_cb)
      log_cb(RETRO_LOG_WARN, "[Kronos] cheat %u rejected: \"%s\"\n", index, code);
}

static int does_file_exist(const char *filename)
{
   struct stat st;
   int result = stat(filename, &st);
   return result == 0;
}

static void extract_basename(char *buf, const char *path, size_t size)
{
   strncpy(buf, path_basename(path), size - 1);
   buf[size - 1] = '\0';

   char *ext = strrchr(buf, '.');
   if (ext)
      *ext = '\0';
}

static void extract_directory(char *buf, const char *path, size_t size)
{
   strncpy(buf, path, size - 1);
   buf[size - 1] = '\0';

   char *base = strrchr(buf, slash);

   if (base)
      *base = '\0';
   else
   {
      buf[0] = '.';
      buf[1] = '\0';
   }
}

/* Address the NetLink modem calls for an ordinary phone number: first line of
   kronos/netlink.txt in the system directory (host name or IP address). Empty
   if there is no file: the core then calls this computer. An address dialed
   in the game (12 digits) takes precedence. */
static void read_netlink_host(void)
{
   char path[PATH_MAX];
   FILE *f;

   netlink_host[0] = '\0';
   snprintf(path, sizeof(path), "%s%ckronos%cnetlink.txt", g_system_dir, slash, slash);
   if ((f = fopen(path, "r")) == NULL)
      return;
   if (fgets(netlink_host, sizeof(netlink_host), f) != NULL)
      netlink_host[strcspn(netlink_host, " \t\r\n")] = '\0';
   fclose(f);
}

void configure_saturn_addon_cart(void)
{
   /* The modem has no save file, and stays plugged with Beetle save names */
   if (use_beetle_saves == 1 && addon_cart_type != CART_NETLINK)
   {
      addon_cart_type = CART_BACKUPRAM4MBIT;
      snprintf(addon_cart_path, sizeof(addon_cart_path), "%s%c%s.bcr", g_save_dir, slash, game_basename);
   }
   else
   {
      if (addon_cart_type == CART_BACKUPRAM4MBIT)
         snprintf(addon_cart_path, sizeof(addon_cart_path), "%s%ckronos%csaturn%c%s-ext512K.ram", g_save_dir, slash, slash, slash, game_basename);
      if (addon_cart_type == CART_BACKUPRAM8MBIT)
         snprintf(addon_cart_path, sizeof(addon_cart_path), "%s%ckronos%csaturn%c%s-ext1M.ram", g_save_dir, slash, slash, slash, game_basename);
      if (addon_cart_type == CART_BACKUPRAM16MBIT)
         snprintf(addon_cart_path, sizeof(addon_cart_path), "%s%ckronos%csaturn%c%s-ext2M.ram", g_save_dir, slash, slash, slash, game_basename);
      if (addon_cart_type == CART_BACKUPRAM32MBIT)
         snprintf(addon_cart_path, sizeof(addon_cart_path), "%s%ckronos%csaturn%c%s-ext4M.ram", g_save_dir, slash, slash, slash, game_basename);
   }
}

static bool disk_set_eject_state(bool ejected)
{
   disk_tray_open = ejected;
   if (ejected)
   {
      Cs2ForceOpenTray();
      return true;
   }
   else
   {
      return (Cs2ForceCloseTray(CDCORE_ISO, disk_paths[disk_index]) == 0);
   }
}

static bool disk_get_eject_state(void)
{
   return disk_tray_open;
}

static bool disk_set_image_index(unsigned index)
{
   if ( disk_tray_open == true )
   {
      if ( index < disk_total ) {
         disk_index = index;
         return true;
      }
   }

   return false;
}

static unsigned disk_get_image_index(void)
{
   return disk_index;
}

static unsigned disk_get_num_images(void)
{
   return disk_total;
}

static bool disk_add_image_index(void)
{
   if (disk_total >= M3U_MAX_FILE || stv_mode)
      return false;
   disk_total++;
   disk_paths[disk_total-1][0] = '\0';
   disk_labels[disk_total-1][0] = '\0';
   return true;
}

static bool disk_replace_image_index(unsigned index, const struct retro_game_info *info)
{
   if (index >= disk_total || stv_mode)
      return false;

   if (!info)
   {
      disk_paths[index][0] = '\0';
      disk_labels[index][0] = '\0';
      disk_total--;

      if ((disk_index >= index) && (disk_index > 0))
         disk_index--;
   }
   else
   {
      snprintf(disk_paths[index], sizeof(disk_paths[index]), "%s", info->path);
      fill_pathname(disk_labels[index], path_basename(disk_paths[index]), "", sizeof(disk_labels[index]));
   }

   return true;
}

static bool disk_set_initial_image(unsigned index, const char *path)
{
   if (!path || (*path == '\0'))
      return false;

   disk_initial_index = index;
   snprintf(disk_initial_path, sizeof(disk_initial_path), "%s", path);

   return true;
}

static bool disk_get_image_path(unsigned index, char *path, size_t len)
{
   if (len < 1)
      return false;

   if (index >= disk_total)
      return false;

   if (disk_paths[index][0] == '\0')
      return false;

   strncpy(path, disk_paths[index], len - 1);
   path[len - 1] = '\0';

   return true;
}

static bool disk_get_image_label(unsigned index, char *label, size_t len)
{
   if (len < 1)
      return false;

   if (index >= disk_total)
      return false;

   if (disk_labels[index][0] == '\0')
      return false;

   strncpy(label, disk_labels[index], len - 1);
   label[len - 1] = '\0';

   return true;
}

static void init_disk_control_interface(void)
{
   unsigned dci_version = 0;

   retro_disk_control_cb.set_eject_state     = disk_set_eject_state;
   retro_disk_control_cb.get_eject_state     = disk_get_eject_state;
   retro_disk_control_cb.set_image_index     = disk_set_image_index;
   retro_disk_control_cb.get_image_index     = disk_get_image_index;
   retro_disk_control_cb.get_num_images      = disk_get_num_images;
   retro_disk_control_cb.add_image_index     = disk_add_image_index;
   retro_disk_control_cb.replace_image_index = disk_replace_image_index;

   retro_disk_control_ext_cb.set_eject_state     = disk_set_eject_state;
   retro_disk_control_ext_cb.get_eject_state     = disk_get_eject_state;
   retro_disk_control_ext_cb.set_image_index     = disk_set_image_index;
   retro_disk_control_ext_cb.get_image_index     = disk_get_image_index;
   retro_disk_control_ext_cb.get_num_images      = disk_get_num_images;
   retro_disk_control_ext_cb.add_image_index     = disk_add_image_index;
   retro_disk_control_ext_cb.replace_image_index = disk_replace_image_index;
   retro_disk_control_ext_cb.set_initial_image   = disk_set_initial_image;
   retro_disk_control_ext_cb.get_image_path      = disk_get_image_path;
   retro_disk_control_ext_cb.get_image_label     = disk_get_image_label;

   disk_initial_index = 0;
   disk_initial_path[0] = '\0';
   if (environ_cb(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &dci_version) && (dci_version >= 1))
      environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &retro_disk_control_ext_cb);
   else
      environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &retro_disk_control_cb);
}

static bool read_m3u(const char *file)
{
   char line[PATH_MAX];
   FILE *f = fopen(file, "r");

   disk_total = 0;

   if (!f)
   {
      log_cb(RETRO_LOG_ERROR, "Could not read file\n");
      return false;
   }

   /* "<": disk_paths has M3U_MAX_FILE entries ("<=" wrote one past the end
      with a 6th line) */
   while (disk_total < M3U_MAX_FILE && fgets(line, sizeof(line), f))
   {
      if (line[0] == '#')
         continue;

      char *carriage_return = strchr(line, '\r');
      if (carriage_return)
         *carriage_return = '\0';

      char *newline = strchr(line, '\n');
      if (newline)
         *newline = '\0';

      if (line[0] == '"')
         memmove(line, line + 1, strlen(line));

      /* an empty line ("" or a lone quote) has no last character */
      if (line[0] != '\0' && line[strlen(line) - 1] == '"')
         line[strlen(line) - 1]  = '\0';

      if (line[0] != '\0')
      {
         if (path_is_absolute(line))
            snprintf(disk_paths[disk_total], sizeof(disk_paths[disk_total]), "%s", line);
         else
            snprintf(disk_paths[disk_total], sizeof(disk_paths[disk_total]), "%s%c%s", g_roms_dir, slash, line);
         fill_pathname(disk_labels[disk_total], path_basename(disk_paths[disk_total]), "", sizeof(disk_labels[disk_total]));
         disk_total++;
      }
   }

   fclose(f);
   return (disk_total != 0);
}

void retro_init(void)
{
   struct retro_log_callback log;
   const char *dir = NULL;

   log_cb                   = NULL;
   perf_get_cpu_features_cb = NULL;
   uint64_t serialization_quirks = RETRO_SERIALIZATION_QUIRK_SINGLE_SESSION;
   /* Performance level for interpreter CPU core is 16 */
   unsigned level           = 16;

   if (environ_cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log))
      log_cb = log.log;

   if (environ_cb(RETRO_ENVIRONMENT_GET_PERF_INTERFACE, &perf_cb))
      perf_get_cpu_features_cb = perf_cb.get_cpu_features;

   if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) && dir)
   {
      strncpy(g_system_dir, dir, sizeof(g_system_dir) - 1);
      g_system_dir[sizeof(g_system_dir) - 1] = '\0';
   }

   if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir) && dir)
   {
      strncpy(g_save_dir, dir, sizeof(g_save_dir) - 1);
      g_save_dir[sizeof(g_save_dir) - 1] = '\0';
   }

   char save_dir[PATH_MAX];
   snprintf(save_dir, sizeof(save_dir), "%s%ckronos%cstv%c", g_save_dir, slash, slash, slash);
   path_mkdir(save_dir);
   snprintf(save_dir, sizeof(save_dir), "%s%ckronos%csaturn%c", g_save_dir, slash, slash, slash);
   path_mkdir(save_dir);

   if (environ_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL))
      libretro_supports_bitmasks = true;

   environ_cb(RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL, &level);

   environ_cb(RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS, &serialization_quirks);

   init_disk_control_interface();
}

bool retro_load_game_common(void)
{
   enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
   if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
      return false;

   // if no compatible context is found, give up
   if (!init_hw_context())
      return false;

   yinit.vidcoretype             = VIDCORE_CS;
   yinit.percoretype             = PERCORE_LIBRETRO;
   yinit.sh2coretype             = SH2CORE_KRONOS_INTERPRETER;
   yinit.sndcoretype             = SNDCORE_LIBRETRO;
   yinit.m68kcoretype            = M68KCORE_MUSASHI;
   yinit.regionid                = REGION_AUTODETECT;
   yinit.languageid              = language_id;
   yinit.mpegpath                = (mpeg_rom_path[0] != '\0') ? mpeg_rom_path : NULL;
   yinit.vsyncon                 = 0;
   yinit.clocksync               = 0;
   yinit.basetime                = 0;
   yinit.usethreads              = 1;
   yinit.numthreads              = numthreads;
   yinit.usecache                = g_usecache;
   yinit.sh2_fast_timing         = g_sh2_fast_timing;
   yinit.skip_load               = 0;
   yinit.stretch                 = 2; //Always ask Kronos core to return a integer scaling
   yinit.extend_backup           = 0;
   yinit.buppath                 = bup_path;
   yinit.meshmode                = (force_downsampling ? IMPROVED_MESH : mesh_mode); // we want improved mesh with downsampling, otherwise it'll cause gfx glitches
   yinit.bandingmode             = banding_mode;
   yinit.wireframe_mode          = wireframe_mode;
   yinit.skipframe               = g_skipframe;
   yinit.stv_favorite_region     = stv_favorite_region;
   yinit.resolution_mode         = resolution_mode;
   yinit.video_filter_type       = video_filter_type;
   yinit.video_upscale_type      = upscale_filter_type;
   yinit.auto_cart               = 1;

   return true;
}

/* Video CD Card ROM in the system directory: raw dump or .zip */
static void find_mpeg_rom(void)
{
   static const char *mpeg_names[] = {
      "kronos%cmpeg.bin", "kronos%cmpeg.zip", "mpeg.bin", "mpeg.zip"
   };
   char name[64];
   unsigned k;
   for (k = 0; k < sizeof(mpeg_names) / sizeof(mpeg_names[0]); k++)
   {
      snprintf(name, sizeof(name), mpeg_names[k], slash);
      snprintf(mpeg_rom_path, sizeof(mpeg_rom_path), "%s%c%s", g_system_dir, slash, name);
      if (does_file_exist(mpeg_rom_path) == 1)
         return;
   }
   mpeg_rom_path[0] = '\0';
}

/* Video CD (White Book): the file INFO.VCD, at LBA 150 (FAD 300), starts with
   "VIDEO_CD" (VCD 1.1 / 2.0), "SUPERVCD" or "HQ-VCD  " (SVCD). It is a mode 2
   form 1 sector: user data at offset 24 of the raw sector (sync 12, header 4,
   subheader 8); offset 16 also tried for images converted to mode 1. The
   disc is opened with the core's own CD interface, so every image format of
   the core is supported, then closed before YabauseInit(). */
static bool disc_is_video_cd(const char *path)
{
   u8 sector[2448];
   bool vcd = false;

   if (path == NULL || path[0] == '\0')
      return false;
   if (ISOCD.Init(path) != 0)
      return false;
   memset(sector, 0, sizeof(sector));
   if (ISOCD.ReadSectorFAD(150 + 150, sector) == 1)
   {
      static const char *ids[] = { "VIDEO_CD", "SUPERVCD", "HQ-VCD  " };
      unsigned k;
      for (k = 0; k < sizeof(ids) / sizeof(ids[0]) && !vcd; k++)
         vcd = (memcmp(sector + 24, ids[k], 8) == 0) || (memcmp(sector + 16, ids[k], 8) == 0);
   }
   ISOCD.DeInit();
   return vcd;
}

/* Clock set by SETTIME: one file per console, like the battery backed RTC,
   next to the saves (kronos/saturn or kronos/stv). */
static void set_rtc_path(const char *machine)
{
   char path[PATH_MAX];
   snprintf(path, sizeof(path), "%s%ckronos%c%s%csmpc.rtc", g_save_dir, slash, slash, machine, slash);
   SmpcSetRtcPath(path);
}

bool retro_load_game(const struct retro_game_info *info)
{
   if (!info)
      return false;

   check_variables();

   snprintf(stv_bios_path, sizeof(stv_bios_path), "%s%ckronos%cstvbios.zip", g_system_dir, slash, slash);
   if (does_file_exist(stv_bios_path) != 1)
   {
      log_cb(RETRO_LOG_WARN, "%s NOT FOUND\n", stv_bios_path);
      snprintf(stv_bios_path, sizeof(stv_bios_path), "%s%cstvbios.zip", g_system_dir, slash);
      if (does_file_exist(stv_bios_path) != 1)
      {
         log_cb(RETRO_LOG_WARN, "%s NOT FOUND\n", stv_bios_path);
      }
   }

   snprintf(bios_path, sizeof(bios_path), "%s%ckronos%csaturn_bios.bin", g_system_dir, slash, slash);
   if (does_file_exist(bios_path) != 1)
   {
      log_cb(RETRO_LOG_WARN, "%s NOT FOUND\n", bios_path);
      snprintf(bios_path, sizeof(bios_path), "%s%csaturn_bios.bin", g_system_dir, slash);
      if (does_file_exist(bios_path) != 1)
      {
         log_cb(RETRO_LOG_WARN, "%s NOT FOUND\n", bios_path);
         snprintf(bios_path, sizeof(bios_path), "%s%csega_101.bin", g_system_dir, slash);
         if (does_file_exist(bios_path) != 1)
         {
            log_cb(RETRO_LOG_WARN, "%s NOT FOUND\n", bios_path);
            snprintf(bios_path, sizeof(bios_path), "%s%cmpr-17933.bin", g_system_dir, slash);
            if (does_file_exist(bios_path) != 1)
            {
               log_cb(RETRO_LOG_WARN, "%s NOT FOUND\n", bios_path);
            }
         }
      }
   }

   extract_basename(game_basename, info->path, sizeof(game_basename));
   extract_directory(g_roms_dir, info->path, sizeof(g_roms_dir));

   // Check if the path lead to a ST-V game
   // Store the game "id", if no game id found then this is most likely not a ST-V game
   char *stvgame = NULL;
   if (strcmp(path_get_extension(info->path), "zip") == 0)
      STVGetSingle(info->path, stv_bios_path, &stvgame);

   if (stvgame != NULL)
      stv_mode = true;

   if (strcmp(path_get_extension(info->path), "m3u") == 0)
   {
      if (!read_m3u(info->path))
         return false;
      else
      {
         // m3u won't work with stv games
         stv_mode = false;
         disk_index = 0;
         // saturn requires real bios to swap discs
         hle_bios_force = false;

         if ((disk_total > 1) && (disk_initial_index > 0) && (disk_initial_index < disk_total))
            if (strcmp(disk_paths[disk_initial_index], disk_initial_path) == 0)
               disk_index = disk_initial_index;
      }
   }
   else
   {
      snprintf(disk_paths[disk_total], sizeof(disk_paths[disk_total]), "%s", info->path);
      fill_pathname(disk_labels[disk_total], path_basename(disk_paths[disk_total]), "", sizeof(disk_labels[disk_total]));
      disk_total++;
   }

   // Video CD Card ROM (raw dump or .zip, see MpegCardLoadRom()). The ROM is
   // loaded for any Saturn disc: the CD block presents the card only to Video
   // CDs and to the games listed in db.c (Cs2IsMpegCardPresent()).
   mpeg_rom_path[0] = '\0';
   if (!stv_mode && (mpeg_card_mode != MPEG_CARD_DISABLED))
   {
      bool is_vcd = disc_is_video_cd(disk_paths[disk_index]);
      if (is_vcd)
         log_cb(RETRO_LOG_INFO, "Video CD disc detected\n");

      find_mpeg_rom();

      // a missing ROM is only worth a message when the card is expected
      if (mpeg_rom_path[0] == '\0')
      {
         if (is_vcd || (mpeg_card_mode == MPEG_CARD_ENABLED))
            log_cb(is_vcd ? RETRO_LOG_ERROR : RETRO_LOG_WARN,
                  "Video CD Card ROM not found in %s (kronos%cmpeg.bin, kronos%cmpeg.zip, mpeg.bin or mpeg.zip): the card is not plugged%s\n",
                  g_system_dir, slash, slash, is_vcd ? ", this Video CD cannot be played" : "");
      }
      else if (is_vcd && hle_bios_force)
         log_cb(RETRO_LOG_WARN, "Video CD: the HLE BIOS has no Video CD player, disable \"Force HLE BIOS\"\n");
   }

   if(stv_mode)
   {
      if (does_file_exist(stv_bios_path) != 1)
      {
         log_cb(RETRO_LOG_ERROR, "This is a ST-V game but we are missing the bios, ABORTING\n");
         return false;
      }

      snprintf(bup_path, sizeof(bup_path), "%s%ckronos%cstv%c%s.ram", g_save_dir, slash, slash, slash, game_basename);
      snprintf(eeprom_dir, sizeof(eeprom_dir), "%s%ckronos%cstv%c", g_save_dir, slash, slash, slash);

      yinit.stvgamepath     = disk_paths[disk_index];
      yinit.stvgame         = stvgame;
      yinit.cartpath        = NULL;
      yinit.carttype        = CART_ROMSTV;
      yinit.stvbiospath     = stv_bios_path;
      yinit.eepromdir       = eeprom_dir;
      set_rtc_path("stv");
   }
   else
   {
      // Real bios is REQUIRED, even if we support HLE bios
      // HLE bios is deprecated and causing more issues than it solves
      // No "autoselect HLE when bios is missing" ever again !
      if (does_file_exist(bios_path) != 1)
      {
         log_cb(RETRO_LOG_ERROR, "This is a Saturn game but we are missing the bios, ABORTING\n");
         return false;
      }
      if (hle_bios_force)
      {
         log_cb(RETRO_LOG_WARN, "HLE bios is enabled, this is for debugging purpose only, expect lots of issues\n");
      }

      if (use_beetle_saves == 1)
         snprintf(bup_path, sizeof(bup_path), "%s%c%s.bkr", g_save_dir, slash, game_basename);
      else
         snprintf(bup_path, sizeof(bup_path), "%s%ckronos%csaturn%c%s.ram", g_save_dir, slash, slash, slash, game_basename);

      // Configure addon cart settings
      configure_saturn_addon_cart();
      if (addon_cart_type == CART_NETLINK)
      {
         read_netlink_host();
         yinit.modemip   = netlink_host;
         yinit.modemport = netlink_port;
      }
      set_rtc_path("saturn");

      yinit.stvgame          = "";
      yinit.cdcoretype       = CDCORE_ISO;
      yinit.cdpath           = disk_paths[disk_index];
      yinit.biospath         = (hle_bios_force ? NULL : bios_path);
      yinit.carttype         = addon_cart_type;
      yinit.cartpath         = addon_cart_path;
      yinit.supportdir       = g_system_dir;
   }

   return retro_load_game_common();
}

bool retro_load_game_special(unsigned game_type, const struct retro_game_info *info, size_t num_info)
{
   return false;
}

void retro_unload_game(void)
{
   frame_savestate_reset();
   state_max_size = 0;

   YabFlushBackups();
   YabauseDeInit();
   snd_ring_clear();

   /* The library may stay loaded between two games (static cores, or a
      frontend that does not reload it): these must restart from scratch.
      first_ctx_reset left at 0 skipped YabauseInit() at the next load and
      context_reset() read the freed _Ygl. disk_total only grew: the next
      game reopened the first disc, and the 6th one wrote past disk_paths. */
   first_ctx_reset         = 1;
   rendering_started       = false;
   stv_mode                = false;
   disk_index              = 0;
   disk_total              = 0;
   initial_resolution_mode = 0;
}

unsigned retro_get_region(void)
{
   if (g_videoformattype == VIDEOFORMATTYPE_NTSC)
      return RETRO_REGION_NTSC;
   if (g_videoformattype == VIDEOFORMATTYPE_PAL)
      return RETRO_REGION_PAL;
   return yabsys.IsPal == 1 ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

unsigned retro_api_version(void)
{
    return RETRO_API_VERSION;
}

void *retro_get_memory_data(unsigned id)
{
   return NULL;
}

size_t retro_get_memory_size(unsigned id)
{
   return 0;
}

void retro_deinit(void)
{
   libretro_supports_bitmasks = false;
}

void retro_reset(void)
{
   YabauseResetNoLoad();
}

void retro_run(void)
{
   bool updated  = false;
   if (!all_devices_ready)
   {
      // Running first frame, so we can assume all devices id were set
      // Let's send input descriptors
      all_devices_ready = true;
      set_descriptors();
   }

   if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
      // Store previous value for some settings
      int prev_resolution_mode = resolution_mode;
      int prev_force_downsampling = force_downsampling;
      int prev_multitap[2] = {multitap[0],multitap[1]};
      bool prev_service_enabled = service_enabled;

      // Check new settings
      check_variables();

      // If resolution_mode > initial_resolution_mode, we'll need a restart to reallocate the max size for buffer
      if (resolution_mode > initial_resolution_mode)
      {
         log_cb(RETRO_LOG_INFO, "Restart the core for the new resolution\n");
         resolution_mode = initial_resolution_mode;
      }
      resolution_need_update = (prev_resolution_mode != resolution_mode || prev_force_downsampling != force_downsampling);
      if (prev_resolution_mode != resolution_mode && VIDCore)
      VIDCore->SetSettingValue(VDP_SETTING_RESOLUTION_MODE, resolution_mode);
      if(PERCore && (prev_multitap[0] != multitap[0] || prev_multitap[1] != multitap[1] || prev_service_enabled != service_enabled))
      PERCore->Init();
      if (VIDCore) VIDCore->SetSettingValue(VDP_SETTING_MESH_MODE, (force_downsampling ? IMPROVED_MESH : mesh_mode)); // we want improved mesh with downsampling, otherwise it'll cause gfx glitches
      if (VIDCore) VIDCore->SetSettingValue(VDP_SETTING_BANDING_MODE, banding_mode);
      if (VIDCore) VIDCore->SetSettingValue(VDP_SETTING_WIREFRAME, wireframe_mode);
      if (VIDCore) VIDCore->SetSettingValue(VDP_SETTING_FILTERMODE, video_filter_type);
      if (VIDCore) VIDCore->SetSettingValue(VDP_SETTING_UPSCALMODE, upscale_filter_type);
      // changing video format on the fly is causing issues
      //if (g_videoformattype != -1)
      //   YabauseSetVideoFormat(g_videoformattype);
      YabauseSetSkipframe(g_skipframe);
   }
   // It appears polling can happen outside of HandleEvents
   update_inputs();
   frame_expected++;
   /* The region is only known once YabauseInit() has read the disc, in
      context_reset(), after the frontend asked for the timing: a PAL game
      was announced at 59.94 Hz and its 882 samples per frame played at the
      NTSC rate. Send the real timing (same maximum geometry, so the
      frontend keeps the GL context). Also covers a disc change to another
      region. */
   if (rendering_started && retro_get_region() != reported_region)
   {
      struct retro_system_av_info av_info;
      retro_get_system_av_info(&av_info);
      environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av_info);
   }

   if (rendering_started) {
     in_retro_run = true;
     YabauseExec();
     in_retro_run = false;
     snd_flush_to_frontend();
   }
}

#ifdef ANDROID
#include <wchar.h>

size_t mbstowcs(wchar_t *pwcs, const char *s, size_t n)
{
   if (!pwcs)
      return strlen(s);
   return mbsrtowcs(pwcs, &s, n, NULL);
}

size_t wcstombs(char *s, const wchar_t *pwcs, size_t n)
{
   return wcsrtombs(s, &pwcs, n, NULL);
}

#endif
