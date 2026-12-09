target_sources(${LIBRARY_NAME} PRIVATE colors.cpp)
target_sources(${UNIT_TESTS_NAME} PRIVATE tests/test_colors.cpp
                                          tests/test_map_spec.cpp)
