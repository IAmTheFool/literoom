# LiteroomLensDb.cmake - the lensfun lens database, only with LITEROOM_LENS_DB=ON.
# DATA only: the XML files are downloaded at configure time; lensfun itself (and GLib) is not
# built or linked. The database is CC BY-SA 3.0: ship data/COPYING.CC_BY-SA_3.0 and credit it.
# Sets LITEROOM_LENS_DB_SOURCE to the folder of XML files.

set(LITEROOM_LENSFUN_GIT_URL "https://github.com/lensfun/lensfun.git" CACHE STRING "lensfun repository")
set(LITEROOM_LENSFUN_GIT_TAG "37238fcef563196fb798f6151cb9023968b26c40" CACHE STRING "lensfun commit for the database")

include(FetchContent)
FetchContent_Declare(literoom_lensfun_data
    GIT_REPOSITORY ${LITEROOM_LENSFUN_GIT_URL}
    GIT_TAG        ${LITEROOM_LENSFUN_GIT_TAG}
    SOURCE_SUBDIR  data/db) # holds no CMakeLists.txt we want: download only
FetchContent_MakeAvailable(literoom_lensfun_data)

set(LITEROOM_LENS_DB_SOURCE ${literoom_lensfun_data_SOURCE_DIR}/data/db)
message(STATUS "literoom: lens database at ${LITEROOM_LENS_DB_SOURCE}")
