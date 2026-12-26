# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

# Kept out of cmake/tests.cmake: both sides append at the end of that file, so
# every upstream addition there collided with these targets on rebase.

# Secret-chat (MTProto end-to-end) crypto unit tests. Standalone, headless;
# links only the crypto core, the auth-key AES-IGE helpers and the generated
# decrypted-layer scheme -- no Main::Session, no network.
add_executable(test_secret_chat)
init_target(test_secret_chat "(tests)")

target_include_directories(test_secret_chat PRIVATE
    ${src_loc}
    ${CMAKE_BINARY_DIR}/Telegram/gen
)

# Same precompiled header the mtproto sources use in the main build; it pulls
# scheme.h (MTPint128/256), crl and range-v3 that mtproto_auth_key.h needs.
target_precompile_headers(test_secret_chat PRIVATE ${src_loc}/mtproto/mtproto_pch.h)

set_source_files_properties(
    ${CMAKE_BINARY_DIR}/Telegram/gen/secret_scheme.cpp
    PROPERTIES GENERATED TRUE
)

nice_target_sources(test_secret_chat ${src_loc}
PRIVATE
    tests/test_secret_chat.cpp
    mtproto/secret_chat/secret_chat_encryption.cpp
    mtproto/secret_chat/secret_chat_encryption.h
    mtproto/mtproto_auth_key.cpp
    mtproto/mtproto_auth_key.h
)

# The secret scheme is generated without a dump-to-text helper, so it links
# cleanly on its own -- unlike the full api scheme in td_scheme.
target_sources(test_secret_chat PRIVATE
    ${CMAKE_BINARY_DIR}/Telegram/gen/secret_scheme.cpp
)

target_link_libraries(test_secret_chat
PRIVATE
    desktop-app::lib_base
    desktop-app::lib_tl
    desktop-app::lib_crl
    desktop-app::lib_storage
    desktop-app::external_qt
    desktop-app::external_openssl
    desktop-app::external_ranges
)

set_target_properties(
    test_secret_chat
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_secret_chat)
add_dependencies(test_secret_chat td_scheme_scheme td_scheme_secret_scheme)

# Decorated-Unicode name folding. Pure QtCore, no Main::Session and no lib_ui:
# it builds the folder alongside the test and checks the table it ships with.
add_executable(test_mg_unicode_fold)
init_target(test_mg_unicode_fold "(tests)")

target_include_directories(test_mg_unicode_fold PRIVATE ${src_loc})

nice_target_sources(test_mg_unicode_fold ${src_loc}
PRIVATE
    tests/test_mg_unicode_fold.cpp
    core/mg_unicode_fold.cpp
    core/mg_unicode_fold.h
)

target_link_libraries(test_mg_unicode_fold
PRIVATE
    desktop-app::external_qt
)

set_target_properties(
    test_mg_unicode_fold
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_unicode_fold)

# Mercurygram folders wire format. Pure QtCore as well: the blob layer holds
# Bot API marked ids and no application type, so the format the phone and the
# bots read is checked without a Main::Session.
add_executable(test_mg_folder_blob)
init_target(test_mg_folder_blob "(tests)")

target_include_directories(test_mg_folder_blob PRIVATE ${src_loc})

nice_target_sources(test_mg_folder_blob ${src_loc}
PRIVATE
    tests/test_mg_folder_blob.cpp
    core/mg_folder_blob.cpp
    core/mg_folder_blob.h
)

target_link_libraries(test_mg_folder_blob
PRIVATE
    desktop-app::external_qt
)

set_target_properties(
    test_mg_folder_blob
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_folder_blob)

# Tracking-parameter stripping. The rule tables are the part that rots, so they
# are checked directly; lib_ui comes in for the entity parser that finds the
# links inside a pasted or copied block of text.
add_executable(test_mg_url_cleaner)
init_target(test_mg_url_cleaner "(tests)")

target_include_directories(test_mg_url_cleaner PRIVATE ${src_loc})

nice_target_sources(test_mg_url_cleaner ${src_loc}
PRIVATE
    tests/test_mg_url_cleaner.cpp
    core/mg_url_cleaner.cpp
    core/mg_url_cleaner.h
)

target_link_libraries(test_mg_url_cleaner
PRIVATE
    desktop-app::lib_ui
    desktop-app::lib_crl
    desktop-app::external_qt
)

set_target_properties(
    test_mg_url_cleaner
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_url_cleaner)

# Clipboard rewriting before a paste: tracking parameters behind link text and
# the line breaks a "white-space" style keeps. lib_ui comes in for its HTML
# parser, which reads the rewritten markup back.
add_executable(test_mg_paste)
init_target(test_mg_paste "(tests)")

target_include_directories(test_mg_paste PRIVATE ${src_loc})

nice_target_sources(test_mg_paste ${src_loc}
PRIVATE
    tests/test_mg_paste.cpp
    core/mg_paste_text.cpp
    core/mg_paste_text.h
    core/mg_url_cleaner.cpp
    core/mg_url_cleaner.h
)

target_link_libraries(test_mg_paste
PRIVATE
    desktop-app::lib_ui
    desktop-app::lib_crl
    desktop-app::external_qt
)

set_target_properties(
    test_mg_paste
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_paste)

# In-chat search operators. Pure QtCore: the parser hands back a filter enum
# and a username, the MTP request and peer lookup stay at the call sites.
add_executable(test_mg_search_query)
init_target(test_mg_search_query "(tests)")

target_include_directories(test_mg_search_query PRIVATE ${src_loc})

nice_target_sources(test_mg_search_query ${src_loc}
PRIVATE
    tests/test_mg_search_query.cpp
    core/mg_search_query.cpp
    core/mg_search_query.h
)

target_link_libraries(test_mg_search_query
PRIVATE
    desktop-app::external_qt
)

set_target_properties(
    test_mg_search_query
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_search_query)

# Mozhi translation helpers: chunk splitting and reply parsing. Pure Qt.
add_executable(test_mg_mozhi)
init_target(test_mg_mozhi "(tests)")

target_include_directories(test_mg_mozhi PRIVATE ${src_loc})

nice_target_sources(test_mg_mozhi ${src_loc}
PRIVATE
    tests/test_mg_mozhi.cpp
    lang/mg_mozhi_text.cpp
    lang/mg_mozhi_text.h
)

target_link_libraries(test_mg_mozhi
PRIVATE
    desktop-app::external_qt
)

set_target_properties(
    test_mg_mozhi
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_mozhi)

# Encrypted vault crypto and formats, with the known-answer vector of
# MercurygramVault.md. QtCore plus OpenSSL for scrypt and AES-GCM.
add_executable(test_mg_vault)
init_target(test_mg_vault "(tests)")

target_include_directories(test_mg_vault PRIVATE ${src_loc})

nice_target_sources(test_mg_vault ${src_loc}
PRIVATE
    tests/test_mg_vault.cpp
    core/mg_vault_crypto.cpp
    core/mg_vault_crypto.h
)

target_link_libraries(test_mg_vault
PRIVATE
    desktop-app::external_qt
    desktop-app::external_openssl
)

set_target_properties(
    test_mg_vault
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

add_dependencies(Telegram test_mg_vault)
