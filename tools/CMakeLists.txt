# The store owner's signing tool and the tests of the store's own code, built
# apart from the app (the editor builds the app itself).
#
#   cmake -S tools -B tools/build -G Ninja && cmake --build tools/build
#   tools/build/store-tests
cmake_minimum_required(VERSION 3.20)
project(deki-store-tools CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(STORE_APP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)

# The catalog reader the app and the signing tool share.
add_library(store-catalog STATIC
    ${STORE_APP_DIR}/src/catalog/CatalogJson.cpp
    ${STORE_APP_DIR}/src/catalog/Ed25519.cpp
    ${STORE_APP_DIR}/src/catalog/Hash.cpp
    ${STORE_APP_DIR}/src/catalog/StoreCatalog.cpp)
target_include_directories(store-catalog PUBLIC ${STORE_APP_DIR}/src/catalog)

# Signing: the key file (locked to the Windows account) and the signing rules.
add_library(store-signing STATIC
    store-sign/StoreKeyFile.cpp
    store-sign/StorePublish.cpp)
target_include_directories(store-signing PUBLIC store-sign)
target_link_libraries(store-signing PUBLIC store-catalog)
if(WIN32)
    target_link_libraries(store-signing PUBLIC bcrypt crypt32)
endif()

add_executable(store-sign store-sign/main.cpp)
target_link_libraries(store-sign PRIVATE store-signing)

# Tests, with the same GoogleTest the editor uses.
include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.14.0
    GIT_SHALLOW TRUE
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(store-tests
    ${STORE_APP_DIR}/tests/StoreCatalogTests.cpp
    ${STORE_APP_DIR}/tests/StoreCryptoTests.cpp
    ${STORE_APP_DIR}/tests/StorePublishTests.cpp)
target_include_directories(store-tests PRIVATE ${STORE_APP_DIR}/tests)
target_link_libraries(store-tests PRIVATE store-signing GTest::gtest_main)

# The app's own logic, without the engine: keeping the catalog, app zips,
# installing, the whole store against a stand-in network. Built with the
# test key, which a release never has.
add_executable(store-app-tests
    ${STORE_APP_DIR}/tests/StoreAppTests.cpp
    ${STORE_APP_DIR}/tests/StoreLayoutTests.cpp
    ${STORE_APP_DIR}/tests/PicturePlanTests.cpp
    ${STORE_APP_DIR}/tests/TactilityInstallTests.cpp
    ${STORE_APP_DIR}/src/store/AnbernicInstall.cpp
    ${STORE_APP_DIR}/src/store/CatalogCache.cpp
    ${STORE_APP_DIR}/src/store/Installed.cpp
    ${STORE_APP_DIR}/src/store/PicturePlan.cpp
    ${STORE_APP_DIR}/src/store/StoreDevice.cpp
    ${STORE_APP_DIR}/src/store/StoreFiles.cpp
    ${STORE_APP_DIR}/src/store/StoreJobs.cpp
    ${STORE_APP_DIR}/src/store/StoreKeys.cpp
    ${STORE_APP_DIR}/src/store/StoreLayout.cpp
    ${STORE_APP_DIR}/src/store/StoreModel.cpp
    ${STORE_APP_DIR}/src/store/TactilityInstall.cpp
    ${STORE_APP_DIR}/src/store/StoredZip.cpp)
target_compile_definitions(store-app-tests PRIVATE DEKI_STORE_TEST_KEYS)
target_link_libraries(store-app-tests PRIVATE store-catalog GTest::gtest_main)

# Reading the store's pictures, with deki-2d's PNG reader: needs the package
# (the Package Manager's clone in packages/) and the engine's headers.
set(DEKI_2D_DIR ${STORE_APP_DIR}/packages/deki-2d CACHE PATH "deki-2d, for the picture tests")
set(DEKI_ENGINE_INCLUDE ${STORE_APP_DIR}/../deki-editor/deki-engine/include CACHE PATH
    "deki-engine's include folder, for the picture tests")
if(EXISTS ${DEKI_2D_DIR}/PngDecoder.cpp AND EXISTS ${DEKI_ENGINE_INCLUDE}/deki/providers/Buffer.h)
    add_executable(store-picture-tests
        ${STORE_APP_DIR}/tests/PictureDecodeTests.cpp
        ${STORE_APP_DIR}/src/store/PictureDecode.cpp
        ${DEKI_2D_DIR}/PngDecoder.cpp)
    target_include_directories(store-picture-tests PRIVATE ${DEKI_2D_DIR} ${DEKI_ENGINE_INCLUDE})
    target_link_libraries(store-picture-tests PRIVATE GTest::gtest_main)
else()
    message(STATUS "store-picture-tests skipped: set DEKI_2D_DIR and DEKI_ENGINE_INCLUDE to build them")
endif()
