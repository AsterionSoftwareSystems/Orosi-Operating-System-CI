/*
* PROJECT:     Orosi Character Map
* LICENSE:     GPL - See COPYING in the top level directory
* FILE:        base/applications/charmap/charmap.cpp
* COPYRIGHT:   Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
*/

#include "precomp.h"
#include "MainWindow.h"

int WINAPI
wWinMain(HINSTANCE hThisInstance,
         HINSTANCE,
         LPWSTR,
         int nCmdShow)
{
    if (FAILED(OleInitialize(nullptr))) return 1;
    struct Apartment { ~Apartment() { OleUninitialize(); } } apartment;
    try {
        CCharMapWindow CharMap;
        return CharMap.Create(hThisInstance, nCmdShow);
    } catch (const std::exception& error) {
        MessageBoxA(nullptr,error.what(),"Orosi Character Map",MB_ICONERROR);
        return 1;
    }
}
