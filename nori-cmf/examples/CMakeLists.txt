set(base_examples
    nori-sample
    #oran-interface-example
    nori-mimo-demo
    nori-simple-rl-sched
    nori-cmf
    nori-cmf-5gLena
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
foreach(tls_example nori-cmf nori-cmf-5gLena)
  if(OPENSSL_FOUND AND TARGET ${tls_example})
    target_link_libraries(${tls_example} ${OPENSSL_SSL_LIBRARY} ${OPENSSL_CRYPTO_LIBRARY})
  endif()
endforeach()
