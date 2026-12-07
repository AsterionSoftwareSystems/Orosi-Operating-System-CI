#pragma once

#define IDD_MSCONFIG_DIALOG       101
#define IDD_TOOLS_PAGE            102
#define IDD_SERVICES_PAGE         103
#define IDD_GENERAL_PAGE          104
#define IDD_STARTUP_PAGE          105
#define IDD_FREELDR_PAGE          106
#define IDD_SYSTEM_PAGE           107
#define IDD_FREELDR_ADVANCED_PAGE 108
#define IDD_BOOT_PAGE             109
#define IDD_BOOT_ADVANCED         110

#define IDC_TAB                       1001
#define IDC_BTN_APPLY                 1002
#define IDC_BTN_HELP                  1003
#define IDC_TOOLS_CMDLINE             1004
#define IDC_BTN_RUN                   1005
#define IDC_SERVICES_LIST             1006
#define IDC_TOOLS_LIST                1007
#define IDC_STARTUP_LIST              1008
#define IDC_BTN_SERVICES_ACTIVATE     1009
#define IDC_BTN_SERVICES_DEACTIVATE   1010
#define IDC_BTN_STARTUP_ACTIVATE      1011
#define IDC_BTN_STARTUP_DEACTIVATE    1012
#define IDC_CBX_NORMAL_START          1013
#define IDC_CBX_DIAGNOSTIC_START      1014
#define IDC_CBX_SELECTIVE_STARTUP     1015
#define IDC_CBX_SYSTEM_INI            1016
#define IDC_CBX_SYSTEM_SERVICE        1017
#define IDC_CBX_STARTUP_ITEM          1018
#define IDC_LIST_BOX                  1019
#define IDC_BTN_CHECK_BOOT_PATH       1020
#define IDC_BTN_SET_DEFAULT_BOOT      1021
#define IDC_BTN_MOVE_UP_BOOT_OPTION   1022
#define IDC_BTN_MOVE_DOWN_BOOT_OPTION 1023
#define IDC_CBX_SAFE_BOOT             1024
#define IDC_CBX_NO_GUI_BOOT           1025
#define IDC_CBX_BOOT_LOG              1026
#define IDC_CBX_BASE_VIDEO            1027
#define IDC_CBX_SOS                   1028
#define IDC_BTN_ADVANCED_OPTIONS      1029
#define IDC_TXT_BOOT_TIMEOUT          1030
#define IDC_CBX_MAX_MEM               1031
#define IDC_TXT_MAX_MEM               1032
#define IDC_SCR_MAX_MEM               1033
#define IDC_CBX_NUM_PROC              1034
#define IDC_DRP_NUM_PROC              1035
#define IDC_CBX_PCI_LOCK              1036
#define IDC_CBX_PROFILE               1037
#define IDC_CBX_IRQ                   1038
#define IDC_TXT_IRQ                   1039
#define IDC_CBX_DEBUG                 1040
#define IDC_CBX_DEBUG_PORT            1041
#define IDC_DRP_DEBUG_PORT            1042
#define IDC_CBX_BAUD_RATE             1043
#define IDC_DRP_DRP_BAUD_RATE         1044
#define IDC_CBX_CHANNEL               1045
#define IDC_TXT_CHANNEL               1046
#define IDC_SCR_CHANNEL               1047
#define IDC_OK                        1048
#define IDC_CANCEL                    1049
#define IDC_BTN_SYSTEM_UP             1050
#define IDC_BTN_SYSTEM_DOWN           1051
#define IDC_BTN_SYSTEM_ENABLE         1052
#define IDC_BTN_SYSTEM_DISABLE        1053
#define IDC_BTN_SYSTEM_FIND           1054
#define IDC_BTN_SYSTEM_NEW            1055
#define IDC_BTN_SYSTEM_EDIT           1056
#define IDC_SYSTEM_TREE               1057
#define IDC_BTN_SYSTEM_ACTIVATE       1058
#define IDC_BTN_SYSTEM_DEACTIVATE     1059

#define IDS_TAB_TOOLS    2001
#define IDS_TAB_SYSTEM   2002
#define IDS_TAB_FREELDR  2003
#define IDS_TAB_STARTUP  2004
#define IDS_TAB_SERVICES 2005
#define IDS_TAB_GENERAL  2006

#define IDS_TOOLS_COLUMN_NAME       2010
#define IDS_TOOLS_COLUMN_DESCR      2011
#define IDS_SERVICES_COLUMN_SERVICE 2012
#define IDS_SERVICES_COLUMN_REQ     2013
#define IDS_SERVICES_COLUMN_VENDOR  2014
#define IDS_SERVICES_COLUMN_STATUS  2015
#define IDS_STARTUP_COLUMN_ELEMENT  2016
#define IDS_STARTUP_COLUMN_CMD      2017
#define IDS_STARTUP_COLUMN_PATH     2018

#define IDS_TOOLS_CMD_NAME  2100
#define IDS_TOOLS_CMD_DESCR 2101
#define IDS_TOOLS_CMD_CMD   2102
#define IDS_TOOLS_CMD_PARAM 2103

#define IDS_TOOLS_INFO_NAME  2104
#define IDS_TOOLS_INFO_DESCR 2105
#define IDS_TOOLS_INFO_CMD   2106
#define IDS_TOOLS_INFO_PARAM 2107

#define IDS_TOOLS_REGEDIT_NAME  2108
#define IDS_TOOLS_REGEDIT_DESCR 2109
#define IDS_TOOLS_REGEDIT_CMD   2110
#define IDS_TOOLS_REGEDIT_PARAM 2111

#define IDS_TOOLS_SYSDM_NAME  2112
#define IDS_TOOLS_SYSDM_DESCR 2113
#define IDS_TOOLS_SYSDM_CMD   2114
#define IDS_TOOLS_SYSDM_PARAM 2115

#define IDS_SERVICES_STATUS_STOPPED 2200
#define IDS_SERVICES_STATUS_RUNNING 2201
#define IDS_SERVICES_YES            2202
#define IDS_SERVICES_UNKNOWN        2203

/* Boot page */
#define IDC_BOOT_PROVIDER      1100
#define IDC_BOOT_LIST          1101
#define IDC_BOOT_SET_DEFAULT   1102
#define IDC_BOOT_SAFEBOOT      1103
#define IDC_BOOT_SAFE_MINIMAL  1104
#define IDC_BOOT_SAFE_ALTSHELL 1105
#define IDC_BOOT_SAFE_DSREPAIR 1106
#define IDC_BOOT_SAFE_NETWORK  1107
#define IDC_BOOT_NOGUIBOOT     1108
#define IDC_BOOT_BOOTLOG       1109
#define IDC_BOOT_BASEVIDEO     1110
#define IDC_BOOT_SOS           1111
#define IDC_BOOT_TIMEOUT       1112
#define IDC_BOOT_ADVANCED      1113
#define IDC_BOOT_NUMPROC       1114
#define IDC_BOOT_NUMPROC_LIST  1115
#define IDC_BOOT_DEBUG         1116

#define IDS_TAB_BOOT               2300
#define IDS_BOOT_CURRENT_OS        2301
#define IDS_BOOT_DEFAULT_OS        2302
#define IDS_BOOT_PROVIDER          2303
#define IDS_BOOT_PROVIDER_HIVE     2304
#define IDS_BOOT_PROVIDER_FREELDR  2305
#define IDS_BOOT_STORE_UNAVAILABLE 2306
#define IDS_BOOT_APPLY_FAILED      2307

#define IDS_MSCONFIG 3000

#define IDI_APPICON 3001
