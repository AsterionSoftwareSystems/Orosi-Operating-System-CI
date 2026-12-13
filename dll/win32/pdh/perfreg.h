/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright 2026 Leeway Open Software */

#ifndef _PDH_PERFREG_H_
#define _PDH_PERFREG_H_

#define PERFREG_NAME 128

/* first = counter data; second = time base or base counter; freq = ticks per second of second */
struct perfreg_sample
{
    WCHAR    name[PERFREG_NAME];
    LONGLONG first;
    LONGLONG second;
    LONGLONG freq;
};

struct perfreg_counter
{
    DWORD  object;                  /* object name index */
    DWORD  index;                   /* counter name index */
    DWORD  type;                    /* PERF_* counter type */
    LONG   scale;                   /* default scale from the provider */
    BOOL   wildcard;                /* instance "*" */
    WCHAR  instance[PERFREG_NAME];
    struct perfreg_sample *cur, *prev;
    DWORD  cur_count, prev_count;
};

PDH_STATUS perfreg_open( const WCHAR *path, struct perfreg_counter **out );
void perfreg_free( struct perfreg_counter *reg );
PDH_STATUS perfreg_collect( struct perfreg_counter *reg );
PDH_STATUS perfreg_calc( DWORD type, const struct perfreg_sample *old, const struct perfreg_sample *cur,
                         double *result );
PDH_STATUS perfreg_value( const struct perfreg_counter *reg, DWORD i, DWORD format, LONG scale,
                          PDH_FMT_COUNTERVALUE *value );
PDH_STATUS perfreg_lookup_index( const WCHAR *name, DWORD *index );
PDH_STATUS perfreg_explain( DWORD index, WCHAR *buffer, DWORD *chars );
PDH_STATUS perfreg_enum_objects( WCHAR *buffer, DWORD *size );
PDH_STATUS perfreg_enum_items( const WCHAR *object, WCHAR *counters, DWORD *counters_size,
                               WCHAR *instances, DWORD *instances_size );

#endif /* _PDH_PERFREG_H_ */
