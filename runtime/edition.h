/*
 * Edition-specific constants for Asphalt 5 PC port:
 *   - Default: Asphalt 5 HD 3.3.7 (1024x600 design resolution)
 *   - -DEDITION_341: Asphalt 5 3.4.1 (854x480 design resolution)
 *   - -DEDITION_324: Asphalt 5 3.2.4 Sony Ericsson (854x480 design resolution)
 */
#ifndef ASPHALT5_EDITION_H
#define ASPHALT5_EDITION_H

#ifdef EDITION_341

#define EDITION_NAME             "3.4.1"
#define EDITION_VERSION_STR      "3.4.1"
#define EDITION_WIN_TITLE        "Asphalt 5 (3.4.1)"
#define EDITION_BANNER_TITLE     "ASPHALT 5"
#define EDITION_APK_LABEL        "Asphalt 5 3.4.1"
#define EDITION_DESIGN_W         854
#define EDITION_DESIGN_H         480

#define EDITION_GUEST_BIN        "build/guest_341.bin"
#define EDITION_GUEST_FALLBACK   "guest_341.bin"
#define EDITION_GAMEDATA_DIR     "gamedata_341"
#define EDITION_GAMEDATA_PARENT  "../gamedata_341"
#define EDITION_EXTRACT_DIR      "analysis/apk_extract_341"
#define EDITION_USERDATA_REL     "build/userdata_341"
#define EDITION_USERDATA_LOCAL   "userdata_341"
#define EDITION_APK_NAME         "Asphalt 5 3.4.1.apk"
#define EDITION_APK_PARENT       "../Asphalt 5 3.4.1.apk"
#define EDITION_APK_GLOB         "*3.4.1*.apk"
#define EDITION_PART_NAME        "Asphalt5_342.zip.part"
#define EDITION_PART_FILE        "build/Asphalt5_342.zip.part"
#define EDITION_CRASH_LOG        "build/asphalt5_341_crash.log"
#define EDITION_INSTALLER_DLG    "Asphalt 5 (3.4.1) — Game Installer"

#define INIT_ARRAY_ADDR          0x001ef590u
#define INIT_ARRAY_COUNT         83u
#define PLT_BASE_ADDR            0x05c37cu
#define PLT_MEMMOVE              0x05c454u
#define PLT_MEMCPY               0x05c508u
#define PLT_MEMCMP               0x05c7ccu
#define PLT_MEMSET               0x05c838u
#define PLT_STRLEN               0x05caa8u

#define FN_GET_JNI_ENV           0x05d694u
#define FN_RESLOADER_INIT        0x05ebb4u
#define FN_MEDIAPLAYER_INIT      0x05dbfcu
#define FN_ASPHALT5_INIT         0x05cbc4u
#define FN_RENDERER_INIT         0x05db58u
#define FN_RENDERER_RESIZE       0x05d6b4u
#define FN_RENDERER_RENDER       0x05db48u
#define FN_NATIVE_RESUME         0x05d644u
#define FN_TOUCH_PRESSED         0x05d5c4u
#define FN_TOUCH_MOVED           0x05d61cu
#define FN_TOUCH_RELEASED        0x05d5b4u
#define FN_KEY_DOWN              0x05d62cu
#define FN_KEY_UP                0x05d634u
#define FN_NATIVE_ACCEL          0x05cfe4u
#define FN_SET_STOP_ON_MUSIC     0x05f924u
#define FN_SCENE_UPDATE_CAMERA   0x098d3cu

#define FN_TRAILER_CREATE        0x0beb1cu
#define FN_CMATRIX_MULT          0x13e1acu
#define FN_CMATRIX_PREMULT       0x13e224u
#define FN_CMATRIX_SETMULT       0x13e29cu
#define FN_CAR_UPDATE_LOD        0x07d438u
#define FN_SCENE_SORT_OBJECTS    0x08dae0u
#define FN_STATIC_IS_VISIBLE2    0x0b5ff4u
#define FN_LIB3D_ENABLE_FOG      0x11a494u
#define FN_LIB3D_DISABLE_FOG     0x11a4ccu
#define FN_LIB3D_SET_FOG_INT     0x11a8d4u
#define FN_CMATRIX_SET_PERSP     0x13ef88u
#define FN_CTRL_DO_ACTION        0x0ee5fcu
#define FN_CTRL_APPLY_SETTINGS   0x0ee508u
#define FN_CTRL_GET_MENU_STR     0x0eecc8u
#define FN_CTRL_RENDER           0x0ef0d0u
#define FN_CTRL_UPDATE           0x0ef3fcu
#define FN_VID_APPLY_SETTINGS    0x113c80u
#define FN_VID_DO_ACTION         0x113d3cu
#define FN_VID_RENDER            0x113e44u
#define FN_VID_GET_MENU_STR      0x114428u
#define FN_VID_UPDATE            0x1146fcu
#define FN_MAINMENU_RENDER_TITLE 0x0f8e34u
#define FN_MAINMENU_RENDER_BAR   0x0f8edcu
#define FN_MAINMENU_ENABLE_RECT  0x0f8f98u
#define FN_MAINMENU_UPD_LIST_POS 0x0f934cu
#define FN_MAINMENU_RENDER_BG    0x0ff3b4u
#define FN_MAINMENU_RENDER_ITEM  0x0ff594u
#define FN_SPRITE_DRAW_STR_W     0x079dc8u
#define FN_SPRITE_PAINT_FRAME    0x077decu
#define FN_LIB3D_PAINT_2D_MOD    0x11caa0u

#define ADDR_CGS_GUARD           0x001f85e8u
#define ADDR_CGS_INSTANCE        0x001f85ecu
#define ADDR_LIB3D_PTR           0x001fa79cu

#define MENU_OFF_HOVER_ITEM      0x7cu
#define MENU_OFF_ACTIVE          0x94u
#define MENU_OFF_SEL_ITEM        0xc8u
#define MENU_OFF_N_ITEMS         0x8d8u
#define MENU_OFF_N_BAR           0x8dcu
#define MENU_OFF_ITEMS           0x8e8u
#define MENU_OFF_BAR_MODE        0x8f0u
#define MENU_OFF_RENDER_FLAG0    0x908u
#define MENU_OFF_RENDER_FLAG1    0x90cu
#define MENU_OFF_CTRL_DIRTY      0x94fu

#elif defined(EDITION_324)

#define EDITION_NAME             "3.2.4"
#define EDITION_VERSION_STR      "3.2.4"
#define EDITION_WIN_TITLE        "Asphalt 5 (3.2.4 SE)"
#define EDITION_BANNER_TITLE     "ASPHALT 5"
#define EDITION_APK_LABEL        "Asphalt 5 3.2.4 SE"
#define EDITION_DESIGN_W         854
#define EDITION_DESIGN_H         480

#define EDITION_GUEST_BIN        "build/guest_324.bin"
#define EDITION_GUEST_FALLBACK   "guest_324.bin"
#define EDITION_GAMEDATA_DIR     "A5 3.2.4/GloftA5HD"
#define EDITION_GAMEDATA_PARENT  "../A5 3.2.4/GloftA5HD"
#define EDITION_EXTRACT_DIR      "analysis/apk_extract_324"
#define EDITION_USERDATA_REL     "build/userdata_324"
#define EDITION_USERDATA_LOCAL   "userdata_324"
#define EDITION_APK_NAME         "A5 3.2.4/Asphalt5 v3.2.4 SE pro.apk"
#define EDITION_APK_PARENT       "../A5 3.2.4/Asphalt5 v3.2.4 SE pro.apk"
#define EDITION_APK_GLOB         "*3.2.4*.apk"
#define EDITION_PART_NAME        "Asphalt5_324.zip.part"
#define EDITION_PART_FILE        "build/Asphalt5_324.zip.part"
#define EDITION_CRASH_LOG        "build/asphalt5_324_crash.log"
#define EDITION_INSTALLER_DLG    "Asphalt 5 (3.2.4 SE) - Game Data"

#define INIT_ARRAY_ADDR          0x00244000u
#define INIT_ARRAY_COUNT         86u
#define PLT_BASE_ADDR            0x07172cu
#define PLT_MEMCPY               0x071828u
#define PLT_STRLEN               0x0719b4u
#define PLT_MEMMOVE              0x071aecu
#define PLT_MEMSET               0x071c9cu
#define PLT_MEMCMP               0x071d5cu

#define FN_JNI_ONLOAD            0x092dacu
#define FN_GET_JNI_ENV           0x072adcu
#define FN_RESLOADER_INIT        0x073d2cu
#define FN_MEDIAPLAYER_INIT      0x072eb0u
#define FN_ASPHALT5_INIT         0x07203cu
#define FN_RENDERER_INIT         0x072e10u
#define FN_RENDERER_RESIZE       0x072afcu
#define FN_RENDERER_RENDER       0x072e00u
#define FN_NATIVE_RESUME         0x072a8cu
#define FN_TOUCH_PRESSED         0x072a0cu
#define FN_TOUCH_MOVED           0x072a64u
#define FN_TOUCH_RELEASED        0x0729fcu
#define FN_KEY_DOWN              0x072a74u
#define FN_KEY_UP                0x072a7cu
#define FN_NATIVE_ACCEL          0x0723c4u
#define FN_SET_STOP_ON_MUSIC     0u
#define FN_SCENE_UPDATE_CAMERA   0x0d1950u
#define FN_VOX_EMITTER_IS_DONE   0x1de5e4u

#define FN_TRAILER_CREATE        0x0f1e08u
#define FN_CMATRIX_MULT          0x153478u
#define FN_CMATRIX_PREMULT       0x1534f0u
#define FN_CMATRIX_SETMULT       0x153568u
#define FN_CAR_UPDATE_LOD        0x0b0118u
#define FN_SCENE_SORT_OBJECTS    0x0c270cu
#define FN_STATIC_IS_VISIBLE2    0x0ea310u
#define FN_LIB3D_ENABLE_FOG      0x12e0e8u
#define FN_LIB3D_DISABLE_FOG     0x12e11cu
#define FN_LIB3D_SET_FOG_INT     0x12e478u
#define FN_CMATRIX_SET_PERSP     0x154cb0u
#define FN_CTRL_DO_ACTION        0x10359cu
#define FN_CTRL_APPLY_SETTINGS   0x1034b0u
#define FN_CTRL_GET_MENU_STR     0x104524u
#define FN_CTRL_RENDER           0x1041f4u
#define FN_CTRL_UPDATE           0x103c28u
#define FN_VID_APPLY_SETTINGS    0x127bc8u
#define FN_VID_DO_ACTION         0x127c88u
#define FN_VID_RENDER            0x127d70u
#define FN_VID_GET_MENU_STR      0x1287c8u
#define FN_VID_UPDATE            0x128014u
#define FN_MAINMENU_RENDER_TITLE 0x10d808u
#define FN_MAINMENU_RENDER_BAR   0x10d8a8u
#define FN_MAINMENU_ENABLE_RECT  0x10d960u
#define FN_MAINMENU_UPD_LIST_POS 0x10e128u
#define FN_MAINMENU_RENDER_BG    0x10de00u
#define FN_MAINMENU_RENDER_ITEM  0x10e630u
#define FN_SPRITE_DRAW_STR_W     0x0ad19cu
#define FN_SPRITE_PAINT_FRAME    0x0ad8a0u
#define FN_LIB3D_PAINT_2D_MOD    0x12fe20u

#define ADDR_CGS_GUARD           0x0024f0f4u
#define ADDR_CGS_INSTANCE        0x0024f0f8u
#define ADDR_LIB3D_PTR           0x002512ecu

#define MENU_OFF_HOVER_ITEM      0x7cu
#define MENU_OFF_ACTIVE          0x94u
#define MENU_OFF_SEL_ITEM        0xc4u
#define MENU_OFF_N_ITEMS         0x8d4u
#define MENU_OFF_N_BAR           0x8d8u
#define MENU_OFF_ITEMS           0x8e8u
#define MENU_OFF_BAR_MODE        0x8f0u
#define MENU_OFF_RENDER_FLAG0    0x908u
#define MENU_OFF_RENDER_FLAG1    0x90cu
#define MENU_OFF_CTRL_DIRTY      0x94fu

#else /* 3.3.7 HD (default) */

#define EDITION_NAME             "3.3.7"
#define EDITION_VERSION_STR      "3.3.7"
#define EDITION_WIN_TITLE        "Asphalt 5 HD"
#define EDITION_BANNER_TITLE     "ASPHALT 5 HD"
#define EDITION_APK_LABEL        "Asphalt 5 HD 3.3.7"
#define EDITION_DESIGN_W         1024
#define EDITION_DESIGN_H         600

#define EDITION_GUEST_BIN        "build/guest.bin"
#define EDITION_GUEST_FALLBACK   "guest.bin"
#define EDITION_GAMEDATA_DIR     "gamedata"
#define EDITION_GAMEDATA_PARENT  "../gamedata"
#define EDITION_EXTRACT_DIR      "analysis/apk_extract"
#define EDITION_USERDATA_REL     "build/userdata"
#define EDITION_USERDATA_LOCAL   "userdata"
#define EDITION_APK_NAME         "Asphalt 5 HD 3.3.7.apk"
#define EDITION_APK_PARENT       "../Asphalt 5 HD 3.3.7.apk"
#define EDITION_APK_GLOB         "*3.3.7*.apk"
#define EDITION_PART_NAME        "AndroidResources_PVRT.zip.part"
#define EDITION_PART_FILE        "build/AndroidResources_PVRT.zip.part"
#define EDITION_CRASH_LOG        "build/asphalt5_crash.log"
#define EDITION_INSTALLER_DLG    "Asphalt 5 HD — Game Installer"

#define INIT_ARRAY_ADDR          0x001f2a48u
#define INIT_ARRAY_COUNT         84u
#define PLT_BASE_ADDR            0x05d060u
#define PLT_MEMMOVE              0x05d138u
#define PLT_MEMCPY               0x05d1ecu
#define PLT_MEMCMP               0x05d4b0u
#define PLT_MEMSET               0x05d51cu
#define PLT_STRLEN               0x05d798u

#define FN_GET_JNI_ENV           0x05de98u
#define FN_RESLOADER_INIT        0x05f3b8u
#define FN_MEDIAPLAYER_INIT      0x05e400u
#define FN_ASPHALT5_INIT         0x05d8b4u
#define FN_RENDERER_INIT         0x05e35cu
#define FN_RENDERER_RESIZE       0x05deb8u
#define FN_RENDERER_RENDER       0x05e34cu
#define FN_NATIVE_RESUME         0x05de48u
#define FN_TOUCH_PRESSED         0x05ddc8u
#define FN_TOUCH_MOVED           0x05de20u
#define FN_TOUCH_RELEASED        0x05ddb8u
#define FN_KEY_DOWN              0x05de30u
#define FN_KEY_UP                0x05de38u
#define FN_NATIVE_ACCEL          0x05dbe8u
#define FN_SET_STOP_ON_MUSIC     0x07e85cu
#define FN_SCENE_UPDATE_CAMERA   0x0bc3c8u

#define FN_TRAILER_CREATE        0x0ddb0cu
#define FN_CMATRIX_MULT          0x13ef5cu
#define FN_CMATRIX_PREMULT       0x13efd4u
#define FN_CMATRIX_SETMULT       0x13f04cu
#define FN_CAR_UPDATE_LOD        0x09c11cu
#define FN_SCENE_SORT_OBJECTS    0x0ac8acu
#define FN_STATIC_IS_VISIBLE2    0x0d4b34u
#define FN_LIB3D_ENABLE_FOG      0x11b284u
#define FN_LIB3D_DISABLE_FOG     0x11b2bcu
#define FN_LIB3D_SET_FOG_INT     0x11b6c4u
#define FN_CMATRIX_SET_PERSP     0x13fd38u
#define FN_CTRL_DO_ACTION        0x0eed80u
#define FN_CTRL_APPLY_SETTINGS   0x0eec88u
#define FN_CTRL_GET_MENU_STR     0x0ef450u
#define FN_CTRL_RENDER           0x0ef86cu
#define FN_CTRL_UPDATE           0x0efb94u
#define FN_VID_APPLY_SETTINGS    0x114ac0u
#define FN_VID_DO_ACTION         0x114b7cu
#define FN_VID_RENDER            0x114c84u
#define FN_VID_GET_MENU_STR      0x115268u
#define FN_VID_UPDATE            0x11551cu
#define FN_MAINMENU_RENDER_TITLE 0x0f9714u
#define FN_MAINMENU_RENDER_BAR   0x0f97bcu
#define FN_MAINMENU_ENABLE_RECT  0x0f98b0u
#define FN_MAINMENU_UPD_LIST_POS 0x0f9c64u
#define FN_MAINMENU_RENDER_BG    0x0ffd24u
#define FN_MAINMENU_RENDER_ITEM  0x0fff04u
#define FN_SPRITE_DRAW_STR_W     0x098470u

#define ADDR_CGS_GUARD           0x001fbe3cu
#define ADDR_CGS_INSTANCE        0x001fbe40u
#define ADDR_LIB3D_PTR           0x001fe270u

#define MENU_OFF_HOVER_ITEM      0x84u
#define MENU_OFF_ACTIVE          0x9cu
#define MENU_OFF_SEL_ITEM        0xccu
#define MENU_OFF_N_ITEMS         0x8dcu
#define MENU_OFF_N_BAR           0x8e0u
#define MENU_OFF_ITEMS           0x8ecu
#define MENU_OFF_BAR_MODE        0x8f4u
#define MENU_OFF_RENDER_FLAG0    0x90cu
#define MENU_OFF_RENDER_FLAG1    0x910u
#define MENU_OFF_CTRL_DIRTY      0x953u

#endif

#if defined(EDITION_341) || defined(EDITION_324)
#define EDITION_WVGA_854 1
#endif

#endif /* ASPHALT5_EDITION_H */
