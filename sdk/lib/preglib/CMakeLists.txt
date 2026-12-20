
# Registry.pol (PReg) engine: read/apply a local GPO Registry.pol per
# [MS-GPREG]. Clean-room; see NODERIV-preglib.md. Linked by gpedit.dll (which
# re-exports PregApplyPolicy as ApplyLocalPolicy) and by userenv.dll.

add_library(preglib pol.cpp apply.cpp)
set_target_cpp_properties(preglib WITH_EXCEPTIONS)
target_include_directories(preglib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(preglib psdk)
