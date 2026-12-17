#ifndef _SRMP_
#define _SRMP_

typedef enum _RM_API_NUMBER
{
    RmAuditSetCommand = 1,
    RmCreateLogonSession = 2,
    RmDeleteLogonSession = 3
} RM_API_NUMBER;

typedef struct _SEP_RM_API_MESSAGE
{
    PORT_MESSAGE Header;
    ULONG ApiNumber;
    union
    {
        UCHAR Fill[PORT_MAXIMUM_MESSAGE_LENGTH - sizeof(PORT_MESSAGE)];
        NTSTATUS ResultStatus;
        struct
        {
            BOOLEAN Enabled;
            ULONG Flags[9];
        } SetAuditEvent;
        LUID LogonLuid;
    } u;
} SEP_RM_API_MESSAGE, *PSEP_RM_API_MESSAGE;


typedef enum _LSAP_API_NUMBER
{
    LsapAdtWriteLogApi = 1,
    LsapComponentTestApi,
    LsapAsyncApi,
    LsapLogonSessionDeletedApi
} LSAP_API_NUMBER;

#define LSAP_AUDIT_SUCCESS          0x00000001
#define LSAP_AUDIT_NAME_TRUNCATED   0x00000002

/* One object-access audit (4656, 4663, 4658) sent by the kernel with LsapAdtWriteLogApi */
typedef struct _LSAP_AUDIT_RECORD
{
    ULONG EventId;
    ULONG Flags;            /* LSAP_AUDIT_* */
    LUID LogonId;           /* subject logon session */
    ULONG_PTR ProcessId;
    ULONG_PTR HandleId;
    ACCESS_MASK AccessMask;
    USHORT SidLength;       /* bytes of the subject SID at Data[0] */
    USHORT TypeLength;      /* bytes of the object type name after it */
    USHORT NameLength;      /* bytes of the object name after that */
    UCHAR Data[ANYSIZE_ARRAY];
} LSAP_AUDIT_RECORD, *PLSAP_AUDIT_RECORD;

typedef struct _LSAP_RM_API_MESSAGE
{
    PORT_MESSAGE Header;
    ULONG ApiNumber;
    union
    {
        UCHAR Fill[PORT_MAXIMUM_MESSAGE_LENGTH - sizeof(PORT_MESSAGE)];
        struct
        {
            ULONG Info1;
        } WriteLog;
        LUID LogonLuid;
        LSAP_AUDIT_RECORD AuditRecord;
    } u;
} LSAP_RM_API_MESSAGE, *PLSAP_RM_API_MESSAGE;

/* Room for the SID and the two names in one message */
#define LSAP_AUDIT_RECORD_DATA_MAX \
    (PORT_MAXIMUM_MESSAGE_LENGTH - sizeof(PORT_MESSAGE) - sizeof(ULONG) - FIELD_OFFSET(LSAP_AUDIT_RECORD, Data))

#endif /* _SRMP_ */
