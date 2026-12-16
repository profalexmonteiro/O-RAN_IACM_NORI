set(base_examples
    nori-sample
    #oran-interface-example
    nori-mimo-demo
    nori-simple-rl-sched
    nori-cmf
)

foreach(
  example
  ${base_examples}
)

build_lib_example(
    NAME ${example}
    SOURCE_FILES ${example}.cc
    LIBRARIES_TO_LINK ${libnori}
                      ${libnr}
                      ${liblte}
  )
endforeach()

# nori-cmf --cmUrl=https://...: mTLS até o Conflict Manager do IACM. Só com
# OpenSSL (libssl-dev); sem ele, o nori-cmf compila como antes e recusa https.
find_package(OpenSSL QUIET)
if(OPENSSL_FOUND AND TARGET nori-cmf)
  target_link_libraries(nori-cmf ${OPENSSL_SSL_LIBRARY} ${OPENSSL_CRYPTO_LIBRARY})
endif()
