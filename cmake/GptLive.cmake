# `speecher live` talks to GPT-Live, which the ChatGPT sign-in reaches only as
# a WebRTC call (docs/research/0010-gpt-live-protocol.md): libdatachannel does
# its ICE, DTLS-SRTP and RTP, and its DTLS needs OpenSSL. The events and the
# assistant's audio come over a Qt websocket.
#
# Off unless asked for: the packages would have to carry OpenSSL's libraries,
# which none of them does yet. Without it, speecher live says so and exits 1.
option(SPEECHER_WITH_GPT_LIVE "Build speecher live, GPT-Live calls over WebRTC (needs OpenSSL)" OFF)
if(SPEECHER_WITH_GPT_LIVE)
  find_package(OpenSSL)
  if(NOT Qt6WebSockets_FOUND OR NOT OpenSSL_FOUND)
    message(FATAL_ERROR "SPEECHER_WITH_GPT_LIVE needs Qt WebSockets and OpenSSL (Debian: libssl-dev).")
  endif()
  set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
  set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
  set(NO_TESTS ON CACHE BOOL "" FORCE)
  # v0.24.6. Its own websocket and the examples' JSON library stay out.
  FetchContent_Declare(libdatachannel
    GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
    GIT_TAG d9617a53201615ef729e99dc39ad6736982d0346
    GIT_SUBMODULES deps/plog deps/usrsctp deps/libjuice deps/libsrtp
    SOURCE_SUBDIR speecher-adds-this-itself
  )
  FetchContent_MakeAvailable(libdatachannel)
  # A function scope, so Qt's code generation stays off for its C and C++.
  function(speecher_add_libdatachannel)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTORCC OFF)
    set(CMAKE_AUTOUIC OFF)
    add_subdirectory("${libdatachannel_SOURCE_DIR}" "${libdatachannel_BINARY_DIR}" EXCLUDE_FROM_ALL)
  endfunction()
  speecher_add_libdatachannel()
  target_sources(speecher_providers PRIVATE
    src/providers/GptLiveCall.cpp
    src/providers/GptLiveCall.h
  )
  target_compile_definitions(speecher_providers PUBLIC SPEECHER_WITH_GPT_LIVE=1)
  target_link_libraries(speecher_providers PRIVATE LibDataChannel::LibDataChannelStatic)
endif()
