set(lwip_src "${IDF_PATH}/components/lwip/lwip/src")
set(mdns_src "${lwip_src}/apps/mdns/mdns.c")
set(mdns_copy "${CMAKE_CURRENT_BINARY_DIR}/mdns_dual.c")
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mdns_src}")
    include("${CMAKE_CURRENT_LIST_DIR}/adapt.cmake")
    foreach(source IN ITEMS mdns_domain.c mdns_out.c)
        configure_file("${lwip_src}/apps/mdns/${source}" "${CMAKE_CURRENT_BINARY_DIR}/${source}" COPYONLY)
    endforeach()
endif()

idf_component_register(
    SRCS "${mdns_copy}" "${CMAKE_CURRENT_BINARY_DIR}/mdns_domain.c" "${CMAKE_CURRENT_BINARY_DIR}/mdns_out.c"
    REQUIRES lwip
)

# Include a reverse PTR for each of five IPv6 slots as well as A/AAAA, SRV
# and TXT in a single announcement. lwIP's one-service default is 512 bytes.
target_compile_definitions(${COMPONENT_LIB} PUBLIC
    LWIP_MDNS_RESPONDER=1 LWIP_MDNS_SEARCH=0 MDNS_MAX_SERVICES=1 MDNS_OUTPUT_PACKET_SIZE=1450)
