function(check source status pattern)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/case.is" "${source}")
  execute_process(COMMAND "${PROGRAM}" "${CMAKE_CURRENT_BINARY_DIR}/case.is"
    RESULT_VARIABLE actual OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT actual EQUAL status OR NOT "${out}${err}" MATCHES "${pattern}")
    message(FATAL_ERROR "Unexpected result ${actual}: ${out}${err}")
  endif()
endfunction()
set(body "use x = let mut:i32 = -1; use other = x; let:i32;")
check("use A = struct { ${body} }; use B = struct { ${body} }; use p = A::x; use q = B::other;" 0
  "A = #4 struct fields=2\nB = #4 struct fields=2\np = #2\nq = #2")
check("use r = let:i32; use S = struct { use x = r; }; use p = S::x;" 0
  "S = #2 struct fields=0\np = #1")
check("use A = struct { use x = let:i32 = 1; }; use B = struct { use x = let:i32 = 2; };" 0
  "A = #3 struct fields=1\nB = #6 struct fields=1")
check("use x = absent;" 1 "unknown name")
check("use x = 1; use x = 2;" 1 "duplicate binding")
check("use x = let:i32 = 2147483648;" 1 "invalid i32 literal")
check("use A = struct { let:i32;" 1 "expected use or let")
check("// eof" 0 "^$")
