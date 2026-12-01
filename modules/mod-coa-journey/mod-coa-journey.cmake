set_property(GLOBAL APPEND PROPERTY ACORE_MODULE_TEST_INCLUDES
    "${CMAKE_SOURCE_DIR}/modules/mod-coa-journey/src")
set_property(GLOBAL APPEND PROPERTY ACORE_MODULE_TEST_SOURCES
    "${CMAKE_SOURCE_DIR}/modules/mod-coa-journey/tests/CoaJourneyRulesTest.cpp"
    "${CMAKE_SOURCE_DIR}/modules/mod-coa-journey/tests/CoaJourneyProtocolTest.cpp")
