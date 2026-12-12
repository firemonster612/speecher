include(FetchContent)

function(speecher_fetch_codex_app_server out_binary)
  set(arch "${CMAKE_SYSTEM_PROCESSOR}")
  if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(arch "${CMAKE_OSX_ARCHITECTURES}")
  elseif(WIN32 AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
    set(arch "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
  endif()
  string(TOLOWER "${arch}" arch)
  if(arch MATCHES "^(arm64|aarch64)$")
    set(arch aarch64)
  elseif(arch MATCHES "^(amd64|x64|x86_64)$")
    set(arch x86_64)
  else()
    message(FATAL_ERROR "No standalone Codex app server for target architecture '${arch}'")
  endif()

  set(archive_extension ".tar.gz")
  if(APPLE)
    set(target "${arch}-apple-darwin")
  elseif(WIN32)
    set(target "${arch}-pc-windows-msvc")
    set(archive_extension ".zip")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(target "${arch}-unknown-linux-musl")
  else()
    message(FATAL_ERROR "No standalone Codex app server for ${CMAKE_SYSTEM_NAME}")
  endif()

  # Digests from https://api.github.com/repos/openai/codex/releases/tags/rust-v0.177.3
  set(version rust-v0.177.3)
  set(sha256_aarch64-apple-darwin ee79984451435eefe5f77ea571dea78639f53ebc2510b71081c9effe1a8766bc)
  set(sha256_x86_64-apple-darwin 0a296b9a751d943b381c5ea1f0f50fffba960064ff1fa4b489e51a189fb14b1c)
  set(sha256_aarch64-pc-windows-msvc 98f26d9226d4d73355398b99dd64b7f37628cdb316cf342fdc77fb7565c81118)
  set(sha256_x86_64-pc-windows-msvc f2b14217748b53c8aa616f6484ff0db76d51ba82ea0b49be38d2853367210abc)
  set(sha256_aarch64-unknown-linux-musl 1b21cb5e8294fb488ec84536fb902a701ec1099b40282eb98369ab1dd5cf4b96)
  set(sha256_x86_64-unknown-linux-musl 0ee6f68013b053c72b1f41db6288797a7a15c76aaa6551860eaa7b4471d3454f)

  set(asset "codex-app-server-${target}${CMAKE_EXECUTABLE_SUFFIX}")
  FetchContent_Declare(codex_app_server
    URL "https://github.com/openai/codex/releases/download/${version}/${asset}${archive_extension}"
    URL_HASH "SHA256=${sha256_${target}}"
    TLS_VERIFY TRUE
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(codex_app_server)
  set(binary "${codex_app_server_SOURCE_DIR}/${asset}")
  if(NOT EXISTS "${binary}")
    message(FATAL_ERROR "Codex app server archive is missing '${asset}'")
  endif()
  set(${out_binary} "${binary}" PARENT_SCOPE)
endfunction()
