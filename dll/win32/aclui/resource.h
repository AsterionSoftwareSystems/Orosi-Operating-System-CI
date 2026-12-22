#pragma once

#define IDD_SECPAGE 101

#define IDC_PRINCIPALS            1001
#define IDC_ADD_PRINCIPAL         1002
#define IDC_REMOVE_PRINCIPAL      1003
#define IDC_ACE_CHECKLIST         1004
#define IDC_LABEL_ALLOW           1005
#define IDC_LABEL_DENY            1006
#define IDC_ADVANCED              1007
#define IDC_LABEL_ADVANCED        1008
#define IDC_LABEL_PERMISSIONS_FOR 1009
#define IDC_OWNER                 1010

#define IDS_PSP_TITLE           1001
#define IDS_UNKNOWN             1002
#define IDS_SPECIAL_PERMISSIONS 1003
#define IDS_PERMISSIONS_FOR     1004
#define IDS_PERMISSIONS         1005
#define IDS_USERDOMAINFORMAT    1006
#define IDS_USERFORMAT          1007

/* own string block (1040-1055): languages without it fall back to English */
#define IDS_CANT_REMOVE_INHERITED 1040
#define IDS_APPLY_FAILED        1041
#define IDS_ADVANCED_ALLOW      1044
#define IDS_ADVANCED_DENY       1045
#define IDS_ADVANCED_NOOWNER    1047
#define IDS_OBJECT_NAME         1048
#define IDS_CHANGE_PERMISSIONS  1049
#define IDS_EDIT_BUTTON         1050
#define IDS_EDIT_TITLE          1051
#define IDS_DACL_EMPTY          1052
#define IDS_DACL_NULL           1053
#define IDS_ACL_NOT_CANONICAL   1054
#define IDS_DENY_EVERYONE       1055

/* Advanced Security Settings (advanced.c): own block, strings 1060-1109 */
#define IDD_ADVANCED            201
#define IDD_ADV_PERMISSIONS     202
#define IDD_ADV_STUB            203
#define IDD_ADV_ENTRY           204
#define IDD_ADV_BLOCK           205
#define IDD_ADV_EFFECTIVE       206
#define IDD_ADV_SHARE           207
#define IDD_ADV_AUDITING        208
#define IDD_ADV_AUDIT_BLOCK     209

#define IDC_ADV_NAME            1101
#define IDC_ADV_OWNER           1102
#define IDC_ADV_CHANGEOWNER     1103
#define IDC_ADV_TAB             1104
#define IDC_ADV_LIST            1105
#define IDC_ADV_ADD             1106
#define IDC_ADV_REMOVE          1107
#define IDC_ADV_EDIT            1108
#define IDC_ADV_INHERITANCE     1109
#define IDC_ADV_RESETTREE       1110
#define IDC_ADV_STUBTEXT        1111
#define IDC_ADV_APPLY           1112
#define IDC_ADV_NAMELABEL       1113
#define IDC_ADV_OWNERLABEL      1114
#define IDC_ADV_INFO            1115
#define IDC_ADV_ENTRIESLABEL    1116
#define IDC_ADV_OWNERRECURSE    1117

#define IDC_ENTRY_PRINCIPAL     1121
#define IDC_ENTRY_SELECT        1122
#define IDC_ENTRY_TYPE          1123
#define IDC_ENTRY_APPLIES       1124
#define IDC_ENTRY_APPLIESLABEL  1125
#define IDC_ENTRY_PERMLABEL     1126
#define IDC_ENTRY_SHOWMORE      1127
#define IDC_ENTRY_PERMS         1128
#define IDC_ENTRY_NOPROPAGATE   1129
#define IDC_ENTRY_CLEARALL      1130

#define IDC_BLOCK_CONVERT       1141
#define IDC_BLOCK_REMOVE        1142
#define IDC_BLOCK_ICON          1143
#define IDC_EFF_INTRO           1151
#define IDC_EFF_LABEL           1152
#define IDC_EFF_NAME            1153
#define IDC_EFF_SELECT          1154
#define IDC_EFF_LINE            1155
#define IDC_EFF_VIEW            1156
#define IDC_EFF_LIST            1157
#define IDC_EFF_REMOTE          1158
#define IDC_SHR_INFO            1171
#define IDC_SHR_LOCLABEL        1172
#define IDC_SHR_LOCATION        1173
#define IDC_SHR_ENTRIESLABEL    1174
#define IDC_SHR_LIST            1175
#define IDC_SHR_ADD             1176
#define IDC_SHR_REMOVE          1177
#define IDC_SHR_VIEW            1178

#define IDS_ADV_CAPTION         1060
#define IDS_ADV_TAB_PERMISSIONS 1061
#define IDS_ADV_TAB_AUDITING    1062
#define IDS_ADV_TAB_EFFECTIVE   1063
#define IDS_ADV_COL_PRINCIPAL   1064
#define IDS_ADV_COL_TYPE        1065
#define IDS_ADV_COL_ACCESS      1066
#define IDS_ADV_COL_FROM        1067
#define IDS_ADV_COL_APPLIES     1068
#define IDS_ADV_SPECIAL         1069
#define IDS_ADV_NONE            1070
#define IDS_ADV_PARENT          1071
#define IDS_ADV_DISABLE_INHERIT 1072
#define IDS_ADV_ENABLE_INHERIT  1073
#define IDS_ADV_EDIT            1074
#define IDS_ADV_VIEW            1075
#define IDS_ADV_AUDIT_STUB      1076
#define IDS_ADV_EFFECTIVE_STUB  1077
#define IDS_ADV_ENTRY_CAPTION   1078
#define IDS_ADV_SHOW_ADVANCED   1079
#define IDS_ADV_SHOW_BASIC      1080
#define IDS_ADV_BASIC_PERMS     1081
#define IDS_ADV_ADVANCED_PERMS  1082
#define IDS_ADV_SPECIAL_PERMS   1083
#define IDS_ADV_OWNER_FAILED    1084
#define IDS_ADV_CLOSE           1085
#define IDS_ADV_RESET_CONFIRM   1086
#define IDS_ADV_SECURITY_TITLE  1087
#define IDS_ADV_RELOAD_FAILED   1088
#define IDS_EFF_COL_ACCESS      1161
#define IDS_EFF_COL_PERM        1162
#define IDS_EFF_COL_LIMITED     1163
#define IDS_EFF_LIMITED_OBJECT  1164
#define IDS_EFF_FAILED          1165
#define IDS_EFF_LIMITED_SHARE   1166 /* also the Share tab */
#define IDS_EFF_INTRO           1167
#define IDS_EFF_REMOTE          1168
#define IDS_SHR_FULL            1181
#define IDS_SHR_CHANGE          1182
#define IDS_SHR_READ            1183
#define IDS_ADV_AUDIT_SUCCESS   1184
#define IDS_ADV_AUDIT_FAIL      1185
#define IDS_ADV_AUDIT_ALL       1186
#define IDS_ADV_AUDIT_ENTRY_CAPTION 1187
#define IDS_ADV_AUDIT_NOPROPAGATE 1188
#define IDS_ADV_AUDIT_RESET_CONFIRM 1189
#define IDS_READ_DENIED         1190
#define IDS_READ_DENIED_PAGE    1191
#define IDS_ADV_OWNER_UNREADABLE 1192
#define IDS_ADV_TAKEOWN_REOPEN  1193
#define IDS_ACL_TOO_LARGE       1089
#define IDS_ADV_APPLIES_0       1090 /* This folder only; 1090-1096 follow APPLIES_FLAGS in advanced.c */

/* controls the page adds at run time */
#define IDC_EDIT_PERMISSIONS    1011
#define IDC_LABEL_EDIT          1012

#define IDB_USRGRPIMAGES 1001

#define IDI_ACLUI_CHECK 113
#define IDI_ACLUI_CHECK_DIMMED 114
#define IDI_ACLUI_ERROR 115
#define IDI_ACLUI_INFO 116
#define IDI_ACLUI_DENY 126
#define IDI_ACLUI_USERS_CHECK 127
#define IDI_ACLUI_IMAGE_120 120
