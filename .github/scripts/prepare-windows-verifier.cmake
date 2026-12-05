# Extract only the standalone verifier, its imported DLLs and upstream notices.
if(NOT IS_ABSOLUTE "${BUILD_DIR}")
    message(FATAL_ERROR "Pass an absolute BUILD_DIR for the Windows verifier cache.")
endif()
set(cache "${BUILD_DIR}/tools")
set(verifier_files gpgv.exe libassuan-9.dll libgcrypt-20.dll libgpg-error-0.dll libnpth-0.dll
    zlib1.dll README.txt pkgversioninfo.txt)
set(archive "${cache}/gnupg-w32-2.5.24_20260923.exe")
set(digest "ea6f9dee2cccd83287432625b8b399173805add81d27067fcaf019c0c4da1ad8")
file(MAKE_DIRECTORY "${cache}")
if(EXISTS "${archive}")
    file(SHA256 "${archive}" cached_digest)
endif()
if(NOT cached_digest STREQUAL digest)
    file(DOWNLOAD "https://gnupg.org/ftp/gcrypt/binary/gnupg-w32-2.5.24_20260923.exe"
        "${archive}.part" EXPECTED_HASH "SHA256=${digest}" TLS_VERIFY ON TIMEOUT 180)
    file(RENAME "${archive}.part" "${archive}")
endif()
set(verifier_dir "${cache}/update-verifier")
file(MAKE_DIRECTORY "${verifier_dir}")
find_program(seven_zip NAMES 7z.exe HINTS "$ENV{ProgramFiles}/7-Zip" REQUIRED)
execute_process(COMMAND "${seven_zip}" e -bso0 -y "-o${verifier_dir}" "${archive}"
    bin/gpgv.exe bin/libassuan-9.dll bin/libgcrypt-20.dll bin/libgpg-error-0.dll
    bin/libnpth-0.dll bin/zlib1.dll README.txt share/gnupg/pkgversioninfo.txt
    COMMAND_ERROR_IS_FATAL ANY)
