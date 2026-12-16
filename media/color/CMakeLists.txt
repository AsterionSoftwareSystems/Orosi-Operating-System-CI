# Windows color defaults: WCS viewing conditions, gamut maps and virtual device models.
foreach(_file D50.camp D65.camp Graphics.gmmp MediaSim.gmmp Photo.gmmp Proofing.gmmp wsRGB.cdmp wscRGB.cdmp)
    add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/${_file} DESTINATION reactos/system32/spool/drivers/color FOR all)
endforeach()
