# Pruebas en la PC: compila los componentes de firmware/components con sus mismos
# CMakeLists.txt, sin ESP-IDF. Se usa con `make test`.
cmake_minimum_required(VERSION 3.20) # ctest --test-dir
project(drivecore_host C)
enable_testing()

get_filename_component(ROOT ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)
set(COMPONENTS_DIR ${ROOT}/firmware/components)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${ROOT}/build/host)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS OFF)
# -UNDEBUG: las pruebas son assert(), también en una compilación Release.
add_compile_options(-Wall -Wextra -Werror -pedantic -UNDEBUG)

# Sustituye a la función de ESP-IDF: cada componente es una biblioteca que solo ve las
# cabeceras de lo que declara. Incluir otro componente sin declararlo no compila.
function(idf_component_register)
    cmake_parse_arguments(ARG "" "" "SRC_DIRS;INCLUDE_DIRS;REQUIRES;PRIV_REQUIRES" ${ARGN})
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Opción sin equivalente en las pruebas: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    get_filename_component(name ${CMAKE_CURRENT_SOURCE_DIR} NAME)
    list(TRANSFORM ARG_SRC_DIRS APPEND "/*.c")
    file(GLOB sources CONFIGURE_DEPENDS ${ARG_SRC_DIRS})
    add_library(${name} STATIC ${sources})
    set(COMPONENT_LIB ${name} PARENT_SCOPE) # como ESP-IDF
    target_include_directories(${name} PUBLIC ${ARG_INCLUDE_DIRS})
    foreach(dependency ${ARG_REQUIRES})
        # Solo se puede depender de los anteriores en COMPONENTS: no hay ciclos.
        if(NOT TARGET ${dependency})
            message(FATAL_ERROR "${name} requiere '${dependency}', que no existe o va después")
        endif()
        target_link_libraries(${name} PUBLIC ${dependency})
    endforeach()
    # PRIV_REQUIRES: componentes de ESP-IDF, que aquí no existen.
    foreach(dependency ${ARG_PRIV_REQUIRES})
        if(TARGET ${dependency})
            target_link_libraries(${name} PRIVATE ${dependency})
        endif()
    endforeach()
endfunction()

# De menor a mayor nivel.
foreach(component obd elm327 telemetry device)
    add_subdirectory(${COMPONENTS_DIR}/${component} ${component})
endforeach()

# Programa que enlaza el ciclo y los componentes OBD y de telemetría.
function(add_program name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE device m)
endfunction()

# Una prueba nueva es solo un archivo *_test.c en esta carpeta.
file(GLOB test_files CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*_test.c)
foreach(file ${test_files})
    get_filename_component(name ${file} NAME_WE)
    add_program(${name} ${file})
    list(APPEND tests ${name})
endforeach()
target_sources(obd_client_test PRIVATE elm327_fake.c)
target_sources(elm327_capture_test PRIVATE elm327_fake.c)
foreach(name obd_client_test elm327_capture_test elm327_test elm327_reply_test elm327_session_test telemetry_test)
    target_link_libraries(${name} PRIVATE elm327)
endforeach()

# Variantes de obd_policy.c, compiladas en la prueba en vez de tomarlas de la biblioteca:
# sin avisos (recorren los 256 servicios) y con los servicios ampliados.
foreach(name obd_request_test obd_limiter_test elm327_test)
    target_sources(${name} PRIVATE ${COMPONENTS_DIR}/obd/src/obd_policy.c)
    target_compile_definitions(${name} PRIVATE DRIVECORE_OBD_POLICY_SILENT)
endforeach()
add_program(obd_policy_extended_test obd_policy_test.c ${COMPONENTS_DIR}/obd/src/obd_policy.c)
target_compile_definitions(obd_policy_extended_test PRIVATE DRIVECORE_OBD_EXTENDED_SERVICES=1)
list(APPEND tests obd_policy_extended_test)

foreach(name ${tests})
    add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${ROOT})
endforeach()

add_program(simulate simulate.c)
add_program(simulate_status simulate_status.c)
add_program(elm327_rfcomm ${ROOT}/tools/elm327_rfcomm.c)
target_link_libraries(elm327_rfcomm PRIVATE elm327)
