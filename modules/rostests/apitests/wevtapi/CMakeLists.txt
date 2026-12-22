add_subdirectory(evt4prov)


list(APPEND SOURCE
    Channel.c
    EvtFormatMessage.c
    PublisherMetadata.c
    EvtQuery.c
    TimeQuery.c
    Export.c
    Storage.c
    QueryList.c
    testlist.c)

add_executable(wevtapi_apitest ${SOURCE})
target_include_directories(wevtapi_apitest PRIVATE ${REACTOS_SOURCE_DIR}/sdk/lib/evtxlib)
target_link_libraries(wevtapi_apitest evtxlib)
set_module_type(wevtapi_apitest win32cui)
add_importlibs(wevtapi_apitest wevtapi advapi32 msvcrt kernel32)
add_rostests_file(TARGET wevtapi_apitest)
