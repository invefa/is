function(check source status pattern)
  string(SHA256 case_id "${source}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/case_${case_id}.is" "${source}")
  execute_process(COMMAND "${PROGRAM}" "${CMAKE_CURRENT_BINARY_DIR}/case_${case_id}.is"
    RESULT_VARIABLE actual OUTPUT_VARIABLE out ERROR_VARIABLE err)
  # Map session-local numbers to their first binding, preserving alias relationships.
  if(status EQUAL 0)
    set(normalized "")
    string(REPLACE "\n" ";" lines "${out}")
    foreach(line IN LISTS lines)
      if(line MATCHES "^([a-zA-Z_][a-zA-Z0-9_]*) = #([0-9]+)(.*)$")
        set(label "${CMAKE_MATCH_1}")
        set(id "${CMAKE_MATCH_2}")
        set(suffix "${CMAKE_MATCH_3}")
        if(NOT DEFINED first_${id})
          set(first_${id} "${label}")
        endif()
        string(APPEND normalized "${label} = @${first_${id}}${suffix}\n")
      elseif(NOT line STREQUAL "")
        message(FATAL_ERROR "Unexpected binding output: ${line}")
      endif()
    endforeach()
    set(out "${normalized}")
  elseif(NOT out STREQUAL "")
    message(FATAL_ERROR "Unexpected partial output: ${out}")
  endif()
  if(NOT actual EQUAL status OR NOT "${out}${err}" MATCHES "${pattern}")
    message(FATAL_ERROR "Unexpected result ${actual}: ${out}${err}")
  endif()
endfunction()
set(body "use x = let mut:i32 = -1; use other = x; let:i32;")
check("use A = struct { ${body} }; use B = struct { ${body} }; use p = A::x; use q = B::other;" 0
  "A = @A struct fields=2\nB = @A struct fields=2\np = @p\nq = @p")
check("use r = let:i32; use S = struct { use x = r; }; use p = S::x;" 0
  "S = @S struct fields=0\np = @r")
check("use A = struct { use x = let:i32 = 1; }; use B = struct { use x = let:i32 = 2; };" 0
  "A = @A struct fields=1\nB = @B struct fields=1")
check("use x = absent;" 1 ":1:9: unknown name")
check("use x = 1; use x = 2;" 1 ":1:16: duplicate binding")
check("use x = let:i32 = 2147483648;" 1 "invalid i32 literal")
check("use A = struct { let:i32;" 1 "expected '}'")
check("// eof" 0 "^$")
check("use S = struct { let:i32; };\nuse x = S::missing;" 1 ":2:12: unknown member")

check("use A = struct { use x = let:=1; }; use B = struct { use x = let:i32 = 1; };" 0
  "A = @A struct fields=1\nB = @A struct fields=1")
check("use A = struct { x:i32, y:i32 }; use B = struct { let { x:i32, y:i32 } };" 0
  "A = @A struct fields=2\nB = @A struct fields=2")
check("use A = i32[1+1,3]; use B = i32[2,3]; use C = i32[2][3]; use D = i32[2;3];" 0
  "A = @A\nB = @A\nC = @C\nD = @C")
check("use A = (i32, i32); use B = (i32,i32); use C = type A; use D = type A; use E = C;" 0
  "A = @A\nB = @A\nC = @C\nD = @D\nE = @C")
check("use A = i32[-1];" 1 "nonnegative array extent")
