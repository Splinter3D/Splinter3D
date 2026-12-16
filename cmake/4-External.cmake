#######################################

find_package(wxWidgets CONFIG REQUIRED COMPONENTS core base gl)

find_package(OpenCASCADE REQUIRED)
set(OCCT_LIBRARIES
    TKernel TKMath TKG3d TKBRep TKGeomBase TKTopAlgo    # geometry and topology
    TKService TKOpenGl TKV3d                            # display
    TKPrim TKBO TKFillet TKOffset TKHLR TKFeat TKMesh   # modelisation
    TKDE TKDESTEP TKDESTL)                              # import/export

find_package(nlohmann_json CONFIG REQUIRED)

# Fast mesh booleans for the cutting pipeline (geometry/manifold/): OCCT's own
# BRepAlgoAPI_Splitter is too slow to score hundreds of grid-split candidates
# per piece (see CUTTING_NOTES.txt's "checking at real scale" section).
find_package(manifold CONFIG REQUIRED)

# HTTPS for telemetry (platform/networking): Schannel on Windows, OpenSSL elsewhere.
find_package(CURL CONFIG REQUIRED)

set(GLFW_LINK_TARGET "")

set(THIRD_PARTY_LIBS wx::core wx::base wx::gl ${OCCT_LIBRARIES} nlohmann_json::nlohmann_json CURL::libcurl manifold::manifold)

if(WIN32)
    # Add Windows-specific libraries for nativefiledialog-extended
    list(APPEND THIRD_PARTY_LIBS ole32 shell32 uuid)
endif()

#######################################

if(ENABLE_TESTS)
    # Provided by the "tests" feature of vcpkg.json (VCPKG_MANIFEST_FEATURES=tests).
    find_package(Catch2 3 CONFIG REQUIRED)
endif()

#######################################
