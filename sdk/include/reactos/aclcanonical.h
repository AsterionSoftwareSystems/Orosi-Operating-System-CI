/*
 * PROJECT:     Orosi Security
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Header-only ACL order and length checks shared by icacls and the Security tab
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

/* Walks the ACEs by their sizes; FALSE when AceCount and AclSize do not describe the same ACEs */
static inline BOOLEAN
AclLengthIsConsistent(const ACL *Acl)
{
    const BYTE *Start = (const BYTE *)Acl;
    ULONG Offset = sizeof(ACL);
    ULONG Index;

    if (Acl->AclSize < sizeof(ACL))
        return FALSE;
    for (Index = 0; Index < Acl->AceCount; Index++)
    {
        const ACE_HEADER *Header;

        if (Offset + sizeof(ACE_HEADER) > Acl->AclSize)
            return FALSE;
        Header = (const ACE_HEADER *)(Start + Offset);
        if (Header->AceSize < sizeof(ACE_HEADER) || (Header->AceSize & 3) ||
            Offset + Header->AceSize > Acl->AclSize)
            return FALSE;
        Offset += Header->AceSize;
    }
    return TRUE;
}

/* 0 explicit deny, 1 explicit allow, 2 inherited; -1 for ACEs that do not take part in the order */
static inline int
AclCanonicalRank(const ACE_HEADER *Header)
{
    BOOLEAN Deny;

    switch (Header->AceType)
    {
        case ACCESS_DENIED_ACE_TYPE:
        case ACCESS_DENIED_OBJECT_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_ACE_TYPE:
        case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
            Deny = TRUE;
            break;
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
            Deny = FALSE;
            break;
        default:
            return -1;
    }
    if (Header->AceFlags & INHERITED_ACE)
        return 2;
    return Deny ? 0 : 1;
}

/*
 * Canonical order: explicit denies, then explicit grants, then inherited ACEs, which keep the
 * order of the ancestors they came from. Call AclLengthIsConsistent first. On failure
 * FirstBadIndex (optional) receives the first ACE that is out of place.
 */
static inline BOOLEAN
AclIsCanonical(const ACL *Acl, ULONG *FirstBadIndex)
{
    const BYTE *Position = (const BYTE *)Acl + sizeof(ACL);
    int Highest = 0;
    ULONG Index;

    for (Index = 0; Index < Acl->AceCount; Index++)
    {
        const ACE_HEADER *Header = (const ACE_HEADER *)Position;
        int Rank = AclCanonicalRank(Header);

        Position += Header->AceSize;
        if (Rank < 0)
            continue;
        if (Rank < Highest)
        {
            if (FirstBadIndex)
                *FirstBadIndex = Index;
            return FALSE;
        }
        Highest = Rank;
    }
    return TRUE;
}
