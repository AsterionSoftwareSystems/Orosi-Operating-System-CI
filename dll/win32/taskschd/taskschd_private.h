/*
 * Copyright 2013 Dmitry Timoshkov
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_TASKSCHD_PRIVATE_H__
#define __WINE_TASKSCHD_PRIVATE_H__

HRESULT TaskService_create(void **obj);
HRESULT TaskDefinition_create(ITaskDefinition **obj);
HRESULT TaskFolder_create(const WCHAR *parent, const WCHAR *path, ITaskFolder **obj, BOOL create);
HRESULT TaskFolderCollection_create(const WCHAR *path, ITaskFolderCollection **obj);
HRESULT RegisteredTask_create(const WCHAR *path, const WCHAR *name, ITaskDefinition *definition, LONG flags,
                              TASK_LOGON_TYPE logon, const WCHAR *user, const WCHAR *password,
                              IRegisteredTask **obj, BOOL create);
HRESULT RegisteredTaskCollection_create(const WCHAR *path, IRegisteredTaskCollection **obj);
HRESULT RepetitionPattern_create(IRepetitionPattern **out);
HRESULT GenericTrigger_create(TASK_TRIGGER_TYPE2 type, ITrigger **trigger);
HRESULT RunningTask_create(const GUID *guid, const WCHAR *path, IRunningTask **obj);
HRESULT RunningTaskCollection_create(const WCHAR *path, LONG flags, IRunningTaskCollection **obj);

HRESULT taskschd_get_typeinfo(REFIID iid, ITypeInfo **info);
HRESULT taskschd_disp_count(UINT *count);
HRESULT taskschd_disp_typeinfo(REFIID iid, UINT index, LCID lcid, ITypeInfo **info);
HRESULT taskschd_disp_names(REFIID iid, REFIID riid, LPOLESTR *names, UINT count, LCID lcid, DISPID *dispid);
HRESULT taskschd_disp_invoke(IDispatch *obj, REFIID iid, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                             DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr);

HRESULT taskschd_enum_create(IUnknown **items, LONG count, IUnknown **out);

WCHAR *get_full_path(const WCHAR *parent, const WCHAR *path);

#endif /* __WINE_TASKSCHD_PRIVATE_H__ */
