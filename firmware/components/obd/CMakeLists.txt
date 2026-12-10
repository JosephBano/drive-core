# Protocolo OBD y política de servicios. No depende de ningún otro componente.
idf_component_register(SRC_DIRS src INCLUDE_DIRS include PRIV_REQUIRES log)

# Tabla de parámetros generada desde vehicle-db/ (obd_params.h y obd_params.c).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(root ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)
set(generator ${root}/tools/gen_params.py)
set(generated ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(GLOB catalogs CONFIGURE_DEPENDS ${root}/vehicle-db/standards/*.json)
# La carpeta también es dependencia, para regenerar si se borra un catálogo. El generador no
# reescribe lo que no cambia; touch evita que se repita en cada compilación.
add_custom_command(OUTPUT ${generated}/obd_params.h ${generated}/obd_params.c
                   COMMAND ${Python3_EXECUTABLE} ${generator} ${generated}
                   COMMAND ${CMAKE_COMMAND} -E touch ${generated}/obd_params.h ${generated}/obd_params.c
                   DEPENDS ${generator} ${catalogs} ${root}/vehicle-db/standards
                           ${root}/vehicle-db/CATALOG_VERSION VERBATIM)
target_sources(${COMPONENT_LIB} PRIVATE ${generated}/obd_params.h ${generated}/obd_params.c)
target_include_directories(${COMPONENT_LIB} PUBLIC ${generated})
