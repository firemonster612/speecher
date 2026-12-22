# The release Ed25519 public key, base64. macOS's Sparkle checks the DMG with
# it; Linux and Windows check the update manifest's signature with it
# (docs/adr/0011-signed-update-manifest.md). A build without it cannot verify
# updates and says so when it checks.
set(SPEECHER_SPARKLE_ED_PUBLIC_KEY "" CACHE STRING
  "Sparkle EdDSA public key that update signatures are checked against")
if(SPEECHER_SPARKLE_ED_PUBLIC_KEY AND NOT SPEECHER_SPARKLE_ED_PUBLIC_KEY MATCHES "^[A-Za-z0-9+/]+=$")
  message(FATAL_ERROR "SPEECHER_SPARKLE_ED_PUBLIC_KEY must be a base64 Ed25519 public key.")
endif()

if(APPLE)
  # The macOS platform backend is Objective-C++. Objective-C too, for ggml's
  # Metal backend: with only OBJCXX enabled CMake compiles its .m files as
  # Objective-C++, where they do not build.
  enable_language(OBJC OBJCXX)

  FetchContent_Declare(sparkle
    URL https://github.com/sparkle-project/Sparkle/releases/download/2.9.6/Sparkle-2.9.6.tar.xz
    URL_HASH SHA256=52bf9e88cdd972fc0c81501377a880e90d47031bd8ca5462488f843e2609e192
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(sparkle)

  set(SPEECHER_SPARKLE_PUBLIC_KEY_PLIST "")
  if(SPEECHER_SPARKLE_ED_PUBLIC_KEY)
    set(SPEECHER_SPARKLE_PUBLIC_KEY_PLIST
      "<key>SUPublicEDKey</key>\n\t<string>${SPEECHER_SPARKLE_ED_PUBLIC_KEY}</string>")
  endif()
  set(SPEECHER_SPARKLE_FRAMEWORK "${sparkle_SOURCE_DIR}/Sparkle.framework")
  add_library(Sparkle::Sparkle SHARED IMPORTED GLOBAL)
  # INTERFACE_INCLUDE_DIRECTORIES names the .framework directory itself: CMake
  # recognizes framework paths and emits -F/-iframework so that
  # #import <Sparkle/Sparkle.h> resolves when compiling consumers.
  set_target_properties(Sparkle::Sparkle PROPERTIES
    FRAMEWORK TRUE
    IMPORTED_LOCATION "${SPEECHER_SPARKLE_FRAMEWORK}/Sparkle"
    IMPORTED_SONAME "@rpath/Sparkle.framework/Versions/B/Sparkle"
    INTERFACE_INCLUDE_DIRECTORIES "${SPEECHER_SPARKLE_FRAMEWORK}"
  )
endif()
