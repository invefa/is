function(check source status pattern)
  string(SHA256 case_id "${source}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/case_${case_id}.iss" "${source}")
  execute_process(COMMAND "${PROGRAM}" "${CMAKE_CURRENT_BINARY_DIR}/case_${case_id}.iss"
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
check("use x:region = let:i32;" 1 "unknown name 'region'")
check("form F<X:scope> => X;" 1 "unknown name 'scope'")
check("form F<T:type> => T;" 0 "F = @F")
check("use x: let = 1;" 1 "binding requires an entity of kind 'region'")
check("use x: const = 20 + 22;" 1 "binding requires an entity of kind 'literal'")
check("use x: const = @const { done 42; };" 1 "binding requires an entity of kind 'literal'")
check("use x: struct = i32;" 1 "binding requires an entity of kind 'struct'")
check("use x: fn = fn(i32): i32;" 1 "binding requires an entity of kind 'fn'")
check("use x: concept = concept<T> { T => type };" 1 "binding requires an entity of kind 'concept'")
check("form F<T: struct> => T; use A = F<i32>;" 1 "form argument must be of kind 'struct'")
check("form F<>: const => 1 + 1; use A = F<>;" 1 "form result must be of kind 'literal'")
check("use x: ::Kinds::Region = let:i32;" 0 "x = @x")
check("use region = i32; use scope = i32; use x:region = 42; use y:scope = x;" 0 "y = @x")
check("use T = { i32 };" 1 "ordinary scope must produce a runtime value")
check("use T = { done i32; };" 1 "expected runtime value")
check("use T = use X = i32 in X;" 0 "T = @T")
check("use T = let x = 1 in i32;" 0 "initializer will not execute")
check("@same { @same {}; };" 1 "control label 'same' is already active")
check("use A = @same; use B = @(const { use same = 1; done @same; }); @(A!) { @(B!) {}; };"
  1 "control label 'same' is already active")
check("use x = 1; @(x!) {};" 1 "control label requires a name entity")
check("use C = concept { undefined_subject => i32 }; C!;" 1 "unknown name 'undefined_subject'")
check("use C = concept { 1 => undefined_constraint }; C!;" 1 "unknown name 'undefined_constraint'")
check("space S { pub concept Recurse<X: patt _> { X => Recurse } }; S::Recurse<1>!;"
  1 "concept evaluation depth limit exceeded")
check("use T = const if (true) { i32 } else i32; let n:T = 42;" 0 "")
check("use F = const { let hidden:i32; done hidden = 42; }; F; hidden" 1 "unknown name 'hidden'")
check("const { let mut x = 1; x = 2; }" 1 "cannot write runtime region at compile time")
check("use x = 1; use x = 2;" 0 ":1:16: warning: replacing binding")
check("use S = space { use x = 1; use x := 2; };" 1 "duplicate binding")
check("use x: ::Kinds::Literal = 1 + 1;" 1 "binding requires an entity of kind 'literal'")
check("use x:i64 = 42;" 1 "binding does not fit its type")
check("use x:is region = let:=1;" 1 "expected '='")
check("use x:fit i64 = 42i64;" 1 "expected '='")
check([=[let value:i32 = 1; use previous = value; let value:str = "next";]=] 0
  "^value = @value\nprevious = @previous\n$")
check("use x = 1; use previous = x; use x:_ = previous;" 0
  "^x = @x\nprevious = @x\n$")
check("space { let x=1; let x=2; };" 1 "duplicate binding 'x'")
check("use x = let:i32 = 2147483648;" 1 "invalid i32 literal")
check("use A = struct { let:i32;" 1 "expected '}'")
check("// eof" 0 "^$")
check("use S = struct { let:i32; };\nuse x = S::missing;" 1 ":2:12: unknown member")

check("use A = struct { use x = let:=1; }; use B = struct { use x = let:i32 = 1; };" 0
  "A = @A struct fields=1\nB = @A struct fields=1")
check("use A = struct { x:i32, y:i32 }; use B = struct { let { x:i32, y:i32 } };" 0
  "A = @A struct fields=2\nB = @A struct fields=2")
check("use A = i32[1+1;3]; use B = i32[2][3]; use C = i32[3][2]; use D = i32[2;3];" 0
  "A = @A\nB = @A\nC = @C\nD = @A")
check("use A = i32[2,3];" 1 "use ';' or successive brackets")
check("let x:struct S { a:i32 } = S{42}; use Alias = S;" 0
  "S = @S struct fields=1\nx = @x\nAlias = @S")
check("use A = (i32, i32); use B = (i32,i32); use C = type A; use D = type A; use E = C;" 0
  "A = @A\nB = @A\nC = @C\nD = @D\nE = @C")
check("use A = i32[-1];" 1 "nonnegative array extent")

check("use A = enum { empty, item(i32, bool), }; use B = enum { empty(), item((i32, bool)) }; use x = A::item; use y = B::item;" 0
  "A = @A enum variants=2\nB = @A enum variants=2\nx = @x\ny = @x")
check("use A = enum { one(i32), two }; use B = enum { two, one(i32) }; use C = enum { one(bool), two }; use D = enum {};" 0
  "A = @A enum variants=2\nB = @B enum variants=2\nC = @C enum variants=2\nD = @D enum variants=0")
check("#isprim(script)\nuse E: enum = enum { empty };" 1 "enum_variant_declaration requires #sugar")
check("#isprim(script)\nuse E: enum = enum { use empty: let = let:(); }; use x = E::empty();" 1
  "enum_variant_call requires #sugar")
check("#isprim(script)\n#sugar([enum_variant_declaration, enum_variant_call])\nuse E: enum = enum { empty }; use x = E::empty();" 0
  "E = @E enum variants=1\nx = @x")
check("enum E { one(i32), empty }; use x = E{};" 1 "exactly one variant assignment")
check("enum E { one(i32), empty }; use x = E{ _.one = 1; _.empty = (); };" 1 "exactly one variant assignment")
check("enum E { one(i32) }; use x = E{ _.one = 1; _.one = 2; };" 1 "exactly one variant assignment")
check("enum E { one(i32) }; use x = E{ _.one += 1 };" 1 "exactly one variant assignment")
check("enum E { one(i32) }; use x = E{ _.bad = 1 };" 1 "unknown enum variant 'bad'")
check("enum E { empty }; use x = E{ _.empty = 1 };" 1 "enum payload type mismatch")
check("enum E { use one: let = let:i32 = 1; };" 1 "requires an uninitialized, non-static region")
check("let external: i32; enum E { use one = external; };" 1 "enum variant must belong to this enum")
check("use A = enum { one, one(i32) };" 1 "duplicate enum variant")
check("use A = enum { item(1) };" 1 "expected type")
check("use A = enum { first }; use b = A::other;" 1 "unknown member")
check("use A = union { x:i32, y:bool; use alias = x; }; use B = union { x:i32, y:bool; use alias = x; }; use C = struct { x:i32, y:bool; use alias = x; }; use p = A::x; use q = B::alias;" 0
  "A = @A union regions=2\nB = @A union regions=2\nC = @C struct fields=2\np = @p\nq = @p")
check("use r = let:i32; use U = union { use external = r; }; use p = U::external;" 0
  "U = @U union regions=0\np = @r")
check("use U = union { index:i32 = 1 };" 1 "union region initializers require a selected member")
check("use T = enum { flag(bool) }; use U = union { e:T, bits:i32 }; use A = (T,U)[2];" 0
  "T = @T enum variants=1\nU = @U union regions=2\nA = @A")

check("use Scalar = i32; use T = ((i32,), bool); use A = T.0.0; use B = (i32, bool).0;" 0
  "Scalar = @Scalar\nT = @T\nA = @Scalar\nB = @Scalar")
check("use T = (i32,); use A = T.1;" 1 "tuple position is out of range")
check("use A = ().0;" 1 "tuple position is out of range")
check("use A = (i32,).9999999999999999999999999999999999;" 1 "invalid i32 literal")
check("use A = struct { x:i32 }; use X = A::0;" 1 "expected identifier")

check("use A = (i32, bool); use i = 1; use B = bool; use T = A.(i); use U = A.1; use V = ((i32, bool),).(i - 1).(i);" 0
  "B = @B\nT = @B\nU = @B\nV = @B")
check("use A = (i32, bool); use i = 1; use T = A::i;" 1 "unknown member 'i'")
check("use T = (i32,).(true);" 1 "tuple position requires a compile-time integer")
check("use T = (i32,).(-1);" 1 "tuple position is out of range")
check("use T = (i32,).(1 + 1);" 1 "tuple position is out of range")
check("use T = (i32,).(0;" 1 "expected '[)]'")
check("use S = struct { x:i32 }; use T = S::(0);" 1 "expected identifier")
check("use B = bool; use i = 1; use S = struct { use T = (i32, bool); }; use U = S::T.(i);" 0
  "S = @S struct fields=0\nU = @B")

check("use B = bool; use I = i32; use T = (x:i32, y:bool); use y = 0; use Y = T.y; use X = T.(y); use E = T.T::x; use Z = T._::y;" 0
  "Y = @B\nX = @I\nE = @I\nZ = @B")
check("use T = (x:i32, y:bool); use U = (x:i32, y:bool); use V = (a:i32, y:bool);" 0
  "T = @T\nU = @T\nV = @V")
check("use T = (a:i32, a:bool);" 1 "duplicate tuple member")

check("struct A { static st:i32 = 1, x:i32 }; struct B { static st:i32 = 1, x:i32 }; struct C { st:i32 = 1, x:i32 }; use p = A::st; use q = B::st;" 0
  "A = @A struct fields=1\nB = @A struct fields=1\nC = @C struct fields=2\np = @p\nq = @p")

check("use A = i32[2i64]; use B = i32[2];" 0 "A = @A\nB = @A")

check("form Make<T: ::Kinds::Type, N: ::Kinds::Literal>: ::Kinds::Type { use Size = const (N + 1); done T[Size]; }; use A = Make<i32,2>; use B = i32[3];" 0
  "Make = @Make\nA = @A\nB = @A")
check("struct Pair<T: ::Kinds::Type> { x:T, y:T }; use Alias = Pair; use A = Alias<i32>; use B = struct { x:i32, y:i32 }; use C = Pair<bool>;" 0
  "Pair = @Pair\nAlias = @Pair\nA = @A struct fields=2\nB = @A struct fields=2\nC = @C struct fields=2")
check("use Make = form<T: ::Kinds::Type>: ::Kinds::Type => type T; use A = Make<i32>; use B = Make<i32>;" 0
  "Make = @Make\nA = @A\nB = @B")
check("use r = let:i32; use Keep = form<R: ::Kinds::Region>: ::Kinds::Region => R; use S = struct { use external = Keep<r>; }; use x = S::external;" 0
  "r = @r\nKeep = @Keep\nS = @S struct fields=0\nx = @r")
check("@site { break:@site; };" 1 "break and continue labels must mark a loop")
check("done:@unknown;" 1 "unknown control label 'unknown'")
check("done:unknown;" 1 "unknown control label 'unknown'")
check("@outer { use outer = 1; done:outer 42; }" 1 "control label requires a name entity")
check("@(42) { 0 }" 1 "control label requires a name entity")
check(":(@outer) { 42 }" 1 "expected")
check("use x = 1 / 0 in const y = 2;" 0 "")
check("use x = 1 / 0 in const x;" 1 "division by zero")
check("use Result = const { use x: ::Kinds::Literal = 20 + 22; done x; };" 1
  "binding requires an entity of kind 'literal'")
check("use Result = const { use x: ::Kinds::Literal = const 20 + 22; done x; };" 0
  "Result = @Result")
check("const Type = { done i32; };" 1 "binding requires an entity of kind 'literal'")
check("fn initial() => 20; const Store = { let mut x = initial(); done x = x + 22; };"
  1 "binding requires an entity of kind 'literal'")
check("use F = form<T: ::Kinds::Type>: ::Kinds::Type => T; use A = F<42>;" 1 "form argument must be of kind 'type'")
check("use F = form<N: ::Kinds::Literal>: ::Kinds::Literal => N; use A = F<20 + 22>;" 1 "form argument must be of kind 'literal'")
check("use F = form<>: ::Kinds::Type => 42; use A = F<>;" 1 "form result must be of kind 'type'")
check("use F = form<T: ::Kinds::Type>: ::Kinds::Type => T; use A = F<>;" 1 "wrong form argument count")
check("use F = form<T:missing>: ::Kinds::Type => T;" 1 "unknown name 'missing'")
check("use F = form<T: ::Kinds::Type,T: ::Kinds::Type>: ::Kinds::Type => T;" 1 "duplicate form parameter")
check("struct A { x:i32 }; struct B { let mut x:i32; };" 0
  "A = @A struct fields=1\nB = @A struct fields=1")
check("struct A { static x:i32 = 0 }; struct B { static mut x:i32 = 0 };" 0
  "A = @A struct fields=0\nB = @B struct fields=0")
check("use f = fn():i32 => 2; use A = i32[f()];" 1 "fn calls are only allowed at runtime")
check("use f = fn():i32 => 2; use S = struct { static x:i32 = f(); };" 1 "fn calls are only allowed at runtime")
check("use f = fn():i32 => 2; use S = struct { x:i32 = f(); };" 1 "fn calls are only allowed at runtime")
check("use Bad = 0b12;" 1 "invalid digit or suffix in base-2 integer literal")
check("use Bad = 0o;" 1 "expected digits after radix prefix")
check("use Bad = 0x_1;" 1 "numeric separator '_' must be between digits of the same radix")
check("use Bad = 'ab';" 1 "character literal requires exactly one Unicode scalar value")
check([=[use Bad = '\u{d800}';]=] 1 "invalid Unicode scalar escape in character literal")
check("use Bad = patt 1..4..0;" 1 "span step must be a nonzero integer")
check("use Bad = patt 1..'a';" 1 "span bounds must both be integers or both be ASCII characters")
check("use S = space { pub use F = form<>: ::Kinds::Literal => F<>; }; use X = S::F<>;" 1
  "form application depth limit exceeded")

check("use _ = 1;" 1 "'_' cannot be bound explicitly")
check("use 1 as _;" 1 "'_' cannot be bound explicitly")
check("space S { use _ = 1; };" 1 "'_' cannot be bound explicitly")
check("space S { pub use item = 1; }; use S::{item as _};" 1 "'_' cannot be bound explicitly")
check("use recurse = fn(n:i32) { _(n) };" 1 "recursive fn requires an explicit result type")
check("let _ = 42; _;" 1 "unknown name '_'")
check("use T = (_: i32, bool);" 1 "'_' cannot be bound explicitly")
