#pragma once

// —— 对话框 ——
#define IDD_MAIN            101
#define IDD_PAGE_LINK       102
#define IDD_PAGE_CLONE      103
#define IDD_PAGE_INSPECT    104
#define IDD_PAGE_SETTINGS   105

#define IDC_STATIC          -1

// —— 图标 ——
#define IDI_APP             1

// —— 内嵌资源 ——
#define IDR_SHELL_EXT_DLL_LZMA  201

// —— 公共控件 ——
#define IDC_TAB             1001
#define IDC_PROGRESS        1002
#define IDC_STATUS          1003
#define IDC_LOG             1004
#define IDC_BTN_CANCEL      1005
#define IDC_BTN_CLEARLOG    1006

// —— 第 1 页：创建链接 ——
#define IDC_LINK_LIST       1101
#define IDC_LINK_ADD_FILE   1102
#define IDC_LINK_ADD_DIR    1103
#define IDC_LINK_ADD_VOL    1104
#define IDC_LINK_REMOVE     1105
#define IDC_LINK_CLEAR      1106
#define IDC_LINK_DEST       1107
#define IDC_LINK_BROWSE     1108
#define IDC_LINK_NAME       1109
#define IDC_LINK_TYPE_HARD  1110
#define IDC_LINK_TYPE_JUNC  1111
#define IDC_LINK_TYPE_SYM   1112
#define IDC_LINK_TYPE_MOUNT 1113
#define IDC_LINK_TYPE_REPL  1114
#define IDC_LINK_TYPE_COPY  1115
#define IDC_LINK_AUTORENAME 1116
#define IDC_LINK_RELATIVE   1117
#define IDC_LINK_RUN        1118
#define IDC_LINK_TYPE       1119

// —— 第 2 页：克隆与智能同步 ——
#define IDC_CLONE_LIST      1201
#define IDC_CLONE_ADD       1202
#define IDC_CLONE_REMOVE    1203
#define IDC_CLONE_CLEAR     1204
#define IDC_CLONE_DEST      1205
#define IDC_CLONE_BROWSE    1206
#define IDC_CLONE_HARDCLONE 1207
#define IDC_CLONE_SYMCLONE  1208
#define IDC_CLONE_SMARTCOPY 1209
#define IDC_CLONE_SMARTMIRR 1210
#define IDC_CLONE_DELOREAN  1211
#define IDC_CLONE_SMARTMOVE 1212
#define IDC_CLONE_OUTER     1213
#define IDC_CLONE_BACKUP    1214
#define IDC_CLONE_ADS       1215
#define IDC_CLONE_RELATIVE  1216
#define IDC_CLONE_RUN       1217
#define IDC_CLONE_MODE      1218

// —— 第 3 页：检查与属性 ——
#define IDC_INSPECT_PATH       1301
#define IDC_INSPECT_BROWSE_FILE 1302
#define IDC_INSPECT_BROWSE_DIR  1303
#define IDC_INSPECT_TYPE       1304
#define IDC_INSPECT_FS         1305
#define IDC_INSPECT_REFCOUNT   1306
#define IDC_INSPECT_STATUS     1307
#define IDC_INSPECT_TARGET     1308
#define IDC_INSPECT_BROWSE_TGT 1309
#define IDC_INSPECT_APPLY      1310
#define IDC_INSPECT_OPEN       1311
#define IDC_INSPECT_LIST       1312

// —— 第 4 页：设置与集成 ——
#define IDC_SET_OUTER       1401
#define IDC_SET_RELATIVE    1402
#define IDC_SET_BACKUP      1403
#define IDC_SET_LOGGING     1404
#define IDC_SET_REMOTE      1405
#define IDC_SET_THIRDFS     1406
#define IDC_SET_SMARTMOVE   1407
#define IDC_SET_PRIV        1408
#define IDC_SET_ELEVATE     1409
#define IDC_SET_INSTALLDIR  1410
#define IDC_SET_SCOPE_HKCU  1411
#define IDC_SET_SCOPE_HKLM  1412
#define IDC_SET_CTX         1413
#define IDC_SET_PROPSHEET   1414
#define IDC_SET_OVERLAY     1415
#define IDC_SET_INSTALL     1416
#define IDC_SET_UNINSTALL   1417
#define IDC_SET_RESTART     1418
