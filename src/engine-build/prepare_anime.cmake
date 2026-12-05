file(MAKE_DIRECTORY "${SOURCE_DIR}/ThirdParty/include")
file(DOWNLOAD
    "https://raw.githubusercontent.com/TianZerL/cmdline/98ec5a291ce824ba6315537ae13e81a45d374e7c/cmdline.h"
    "${SOURCE_DIR}/ThirdParty/include/cmdline.h"
    EXPECTED_HASH SHA1=383044e4fbc6066249d4102a39431d67ed3657c7
    TLS_VERIFY ON)
