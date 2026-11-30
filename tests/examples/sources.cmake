get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(GLOB_RECURSE example_sources "${repo}/examples/*.iss" "${repo}/examples/*.isp")
list(FILTER example_sources EXCLUDE REGEX "/examples/diagnostics/")
