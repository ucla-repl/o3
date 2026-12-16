add_library_unity(
  duckdb_esp OBJECT esp.cpp hypergraph.cpp
  o3.cpp deepen_prune.cpp)

set(ALL_OBJECT_FILES
    ${ALL_OBJECT_FILES} $<TARGET_OBJECTS:duckdb_esp>
    PARENT_SCOPE)
