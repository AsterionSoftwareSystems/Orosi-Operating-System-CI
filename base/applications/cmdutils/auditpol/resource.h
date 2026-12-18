#pragma once

#define IDS_USAGE                    100
#define IDS_USAGE_GET                101
#define IDS_USAGE_SET                102
#define IDS_USAGE_LIST               103
#define IDS_USAGE_CLEAR              104
#define IDS_USAGE_REMOVE             105
#define IDS_USAGE_BACKUP             106
#define IDS_USAGE_RESTORE            107
#define IDS_USAGE_RESOURCESACL       108
#define IDS_USERS_DEFINED            109
#define IDS_USER_ACCOUNT             110
#define IDS_SID                      111
#define IDS_NO_USER_POLICY           112
#define IDS_SUCCESS                  113
#define IDS_SD                       114
#define IDS_NO_GLOBAL_SACL           115
#define IDS_SACL_ENTRY               116
#define IDS_SID_ERROR                117
#define IDS_SETTING_NONE             118
#define IDS_SETTING_SUCCESS          119
#define IDS_SETTING_FAILURE          120
#define IDS_SETTING_BOTH             121
#define IDS_ERROR                    122
#define IDS_HEADER_POLICY            123
#define IDS_HEADER_CATEGORY          124
#define IDS_HEADER_SETTING           125
#define IDS_HEADER_OPTION            126
#define IDS_HEADER_VALUE             127
#define IDS_HEADER_GUID              128
#define IDS_ENABLED                  129
#define IDS_DISABLED                 130
#define IDS_OPEN_FAILED              131
#define IDS_CSV_GET                  132
#define IDS_CSV_BACKUP               133
#define IDS_CSV_LIST                 134
#define IDS_POLICY_TARGET            135
#define IDS_AUDIT_NONE               136
#define IDS_AUDIT_SUCCESS            137
#define IDS_AUDIT_FAILURE            138
#define IDS_AUDIT_BOTH               139
#define IDS_CLEAR_CONFIRM            140
#define IDS_USAGE_RESOURCESACL_2     141

/* texts too long for one rc string, and their continuations */
#define IDS_CONTINUED { IDS_USAGE_RESOURCESACL, IDS_USAGE_RESOURCESACL_2 }
