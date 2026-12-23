# ./build.sh --arch <arch> sdk: the headers, libraries, startup object and toolchain file a
# program built outside this tree needs (tools/sdk/make_sdk.py). It is not part of ALL.
set(FEATHEROS_SDK_DIR ${CMAKE_BINARY_DIR}/sdk)
add_custom_target(featheros_sdk
    COMMAND python3 ${PROJECT_SOURCE_DIR}/tools/sdk/make_sdk.py
        --arch ${ARCH} --source-root ${SRCROOT} --out ${FEATHEROS_SDK_DIR}
        --linker-script ${SRCROOT}/user/linker_${ARCH}.ld --crt0 $<TARGET_OBJECTS:featheros_crt0>
        --library $<TARGET_FILE:featheros_c> --library $<TARGET_FILE:featheros_cxx>
        --library $<TARGET_FILE:featheros_user_support>
        --eh-library ${CMAKE_BINARY_DIR}/llvm-runtime/libfeatheros_eh.a
        --zlib-dir ${CMAKE_BINARY_DIR}/zlib
    DEPENDS featheros_c featheros_cxx featheros_user_support featheros_crt0
    COMMENT "FeatherOS SDK in ${FEATHEROS_SDK_DIR}"
    VERBATIM)
