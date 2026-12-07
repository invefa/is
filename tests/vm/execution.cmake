function(check mode source status expected)
  string(SHA256 case_id "${mode}:${source}")
  set(path "${CMAKE_CURRENT_BINARY_DIR}/vm_entry_${case_id}.iss")
  file(WRITE "${path}" "${source}")
  execute_process(COMMAND "${PROGRAM}" "${mode}" "${path}"
    RESULT_VARIABLE actual OUTPUT_VARIABLE out ERROR_VARIABLE err ENCODING UTF-8)
  if(status EQUAL 0)
    if(NOT actual EQUAL 0 OR NOT out STREQUAL "${expected}\n" OR NOT err STREQUAL "")
      message(FATAL_ERROR "${source}\nExpected ${expected}, got ${actual}: ${out}${err}")
    endif()
  elseif(NOT actual EQUAL status OR NOT err MATCHES "${expected}" OR NOT out STREQUAL "")
    message(FATAL_ERROR "${source}\nExpected failure ${expected}, got ${actual}: ${out}${err}")
  endif()
endfunction()

check(--run "{ use x = 2; x + 3 }" 0 "5")
check(--run "{ 1 + 2; }" 0 "()")
check(--run "{}" 0 "()")
check(--run "(2 + 3) * 4 - 8 / 2 / 2" 0 "18")
check(--run "84/**//* 中文 //\ncomments */ / 2" 0 "42")
check(--run [=["/* literal */"]=] 0 "/* literal */")
check(--run "42\n /* comment" 1 ":2:2: unterminated block comment")
check(--run "use x = let mut:i32 = 1; use alias = x; use later = x + 1; use saved = let:i32 = later; alias = 5; later * 10 + saved" 0 "62")
check(--run "use x = let:i32; use alias = x; alias = 7; x" 0 "7")
check(--run "use unused = 1 / 0; 42" 0 "42")
check(--run "use x = let:i32; x" 1 "uninitialized region")
check(--run "use x = let:i32 = 2; x = 3;" 1 "immutable region")
check(--run "use S = struct { use x = let:i32; }; S::x" 1 "no instance")
check(--run "use x = absent; 2" 1 "unknown name")
check(--run "2 / 0" 1 ":1:3: division by zero")
check(--run "-2147483648 / -1" 1 "i32 overflow")
check(--run "2147483647 + 1" 1 "i32 overflow")
check(--run "{ 1 } 2" 1 "unexpected token")
check(--emit-vm "use x = let:i32 = 3; use alias = x; alias" 0 "slots 1\nconst.i32 3\nstore 0\nload 0\nret.i32")
check(--emit-vm "use S = struct { let:i32; }; 1 / 0" 0 "slots 0\nconst.i32 1\nconst.i32 0\ndiv\nret.i32")
check(--run "use x = 3; use f = { x + 1 }; { use x = 8; f * x }" 0 "32")
check(--run "use x = let mut:i32 = 0; use next = { use y = let:i32; y = x + 1; x = y; y }; next * 10 + next" 0 "12")
check(--run "{ use hidden = 3; }; hidden" 1 "unknown name")
check(--run "use x = let mut:i32 = 1; use f = { x = 8; }; x" 0 "1")
check(--run "use x = let mut:i32 = 1; use f = { x = 8; }; f; x" 0 "8")
check(--run "use f = { 1; }; { f }" 0 "()")
check(--run "{ 2 } * { { 3 } }" 0 "6")
check(--run "{} + 1" 1 "expected numeric operand")

check(--run "use 初值 = 20; use 变量 = let mut:=初值 + 1; 变量 = 变量 * 2; 变量" 0 "42")
check(--run "use 甲 = let:=1; 甲 = 2;" 1 "immutable region")
check(--run "use 甲 = let:={};" 1 "incompatible region initializer")
check(--emit-vm "const (20 + 22)" 0 "slots 0\nconst.i32 42\nret.i32")
check(--emit-vm "const (20 + 1) * 2" 0 "slots 0\nconst.i32 42\nret.i32")
check(--run "let x = 1; const x + 2" 1 "compile-time constant")
check(--run "let x = 2; const (20 * 2) + x" 1 "compile-time constant")
check(--run "let x = 2; (const 20 * 2) + x" 0 "42")
check(--run "use add = fn(a:i32,b:i32):i32 => a + b; add(const 20 + 1, 21)" 0 "42")
check(--emit-vm "(1 / 0)!" 1 "division by zero")
check(--run "let { a:i32 = 2, b = 3, }; use { c = a * b, d = c + 4, }; d" 0 "10")
check(--run "let mut x = 1, y = 3; x = 2; x + y" 0 "5")
check(--run "use Build = @const { let mut:i32 = 0 }; use a = Build, b = Build!; b = 42; a" 0 "42")
check(--run "use n = 1; use Build = @const { n }; { use n = 2; Build! }" 0 "1")
check(--run "use delayed = @const { missing }; 3" 0 "3")
check(--run "use n = 42; use name = @n; @:name!" 0 "42")
check(--run "use S = space { pub use a = b + 2; use b = 40; }; use S::*; use S::*; a" 0 "42")
check(--run "use S = space { use a = b; use b = a; }; 0" 1 "cyclic space binding")
check(--run "use S = space { use a = 42; }; S::a" 1 "member 'a' is private")
check(--run "use S = space { pub use a = 42; }; use a = 1; use S::*; a" 1 "conflicting import")
check(--run "use S = space { pub use Build = @const { n + 1 }; use n = 41; }; S::Build!" 0 "42")
check(--run "use add = fn(a:i32,b:i32):i32 { a + b }; add(20,22)" 0 "42")
check(--run "use twice = fn(a:i32):i32 => a * 2; twice(twice(5))" 0 "20")
check(--run "use f = fn(_:i32):() {}; f(1)" 0 "()")
check(--run "use f = fn(x:i32):i32 => x; f()" 1 "wrong argument count")
check(--run "use f = fn(x:i32):i32 {}; 0" 1 "fn result type mismatch")
check(--run "use f = fn(n:i32):i32 { let mut y = n; y = y * 2; y }; f(21)" 0 "42")
check(--run "use f = fn(n:i32):i32 => n * 2; const (f(21))" 1 "fn calls are only allowed at runtime")
check(--run "use f = fn():i32 => 42; f()!" 1 "fn calls are only allowed at runtime")
check(--run "use f = fn():i32 => 42; const { f(); }; 0" 1 "fn calls are only allowed at runtime")
check(--run "use S = space { pub use a = @b; pub use b = @c; pub use c = @a; }; assert_const<concept { S::a => patt use (as A) = _, (@:S::a) <=> S::b }!>" 0 "()")
check(--run "use S = space { pub use a = b; pub use b = a; }; 0" 1 "cyclic space binding")

check(--run "use S = space { use a = 1; } use p = S::a;" 1 "expected ';' after use binding")
check(--run "use S = space { use a = 1; }; S::a" 1 "note: mark this binding with 'pub' to export it")
check(--run "fn f(n:i32):i32 => n; f(true)" 1 "argument 1: expected i32, found bool")
check(--run "fn f(n:i32):i32 => n; f()" 1 "expected 1, found 0")
check(--run "if(true) 42" 1 "if without else must produce ()")

check(--run "const if(true) 42 else 1 / 0" 0 "42")
check(--run "if(false) 1 / 0 else 42" 0 "42")
check(--run "if(true) 42 else missing" 1 "unknown name")
check(--run "if(true) 42 else false" 1 "branch type mismatch")
check(--run "if(1) ()" 1 "expected bool condition")
check(--run "let flag:bool = 2 + 2 >= 4; if(flag) false else true" 0 "false")
check(--run "let x:i32; if(false) { x = 1; } else { x = 42; }; x" 0 "42")
check(--run "let x:i32; if(false) { x = 1; }; x" 1 "uninitialized region")
check(--run "let x:i32; if(true) { x = 1; }; x = 2;" 1 "immutable region")
check(--run "use f = fn(b:bool):bool => b != false; f(const (1 < 2))" 0 "true")
check(--run "use f = fn(b:bool):bool => b == true; f(2 <= 1)" 0 "false")
check(--run "use f = fn(b:bool):bool => b; f(1)" 1 "argument type mismatch")
check(--run "let flag = true; flag = 1;" 1 "assignment type mismatch")
check(--run "const (false < true)" 1 "incompatible comparison operands")
check(--run "use S = space { pub use r = let mut:i32 = 1; }; use T = struct { use external = S::r; }; use x = S::r; x = 42; x" 0 "42")
check(--run "const (if(-8 % 3 == -2) 42 else 0)" 0 "42")
check(--run "if(131 % 127 == 4) 42 else 0" 0 "42")

check(--run "use S = space { pub use sum = fn(n:i32):i32 { let copy = n; if(n == 0) 0 else sum(n - 1) + copy }; }; 1 + S::sum(9)" 0 "46")
check(--run "use S = space { pub use odd = fn(n:i32):bool => if(n == 0) false else even(n - 1); use even = fn(n:i32):bool => if(n == 0) true else odd(n - 1); }; S::odd(9)" 0 "true")
check(--run "use S = space { pub use spin = fn():i32 => spin(); }; S::spin()" 1 "VM call depth limit exceeded")
check(--run "use S = space { pub use f = fn():i32 => const (f()); }; 0" 1 "fn calls are only allowed at runtime")
check(--run "let mut x = 0; use f = fn(a:i32, b:i32):i32 => a * 10 + b; f({x = x + 1; x}, {x = x + 1; x})" 0 "12")
check(--emit-vm "use f = fn(a:i32):i32 => a; f(2) + f(3)" 0 "slots 0\nconst.i32 2\ncall 0\nconst.i32 3\ncall 0\nadd\nret.i32\nfn 0 params 1\nslots 1\nload 0\nret.i32")

check(--run "use S = space { pub use count = implementation; use implementation = fn(n:i32):i32 => if(n == 0) 0 else count(n - 1) + 1; }; S::count(42)" 0 "42")
check(--run "use S = space { pub use n = f(21); use f = fn(x:i32):i32 => x * 2; }; S::n" 0 "42")
check(--run "use S = space { use f = fn():i32 => false; }; 0" 1 "fn result type mismatch")

check(--run "let flag = true; !flag" 0 "false")
check(--run "use f = fn():bool => false; !f()" 0 "true")
check(--run "const (!!(1 < 2))" 0 "true")
check(--run "!1" 1 "logical not requires bool")
check(--run "use value = 42; (@value)!" 0 "42")
check(--run "assert_const<concept { (@missing)! <=> (@missing) }!>" 0 "()")
check(--run "use Build = @const { missing }; use Alias = (@Build)!; 42" 0 "42")
check(--run "use Build = @const { missing }; ((@Build)!)!" 1 "unknown name")
check(--run "use Build = @const { space { pub use result = 42; } }; use Build!; result" 0 "42")
check(--run "!true!" 0 "false")
check(--run "use true = 1; true" 1 "expected identifier")

check(--run "let x: (i32, bool).0 = 42; x" 0 "42")
check(--run "use S = space { pub use Build = @const { missing }; }; use B = @:S::Build; 42" 0 "42")

check(--run "use A = (bool, i32); use i = 1; let a: A.(i) = 1; 1 + a" 0 "2")
check(--run "use index = fn(n:i32):i32 => n - 1; let a: (i32, bool).(index(1)) = 42; a" 1 "fn calls are only allowed at runtime")
check(--run "use index = form<N: ::Kinds::Literal>: ::Kinds::Literal => const (N - 1); let a: (i32, bool).(index<1>) = 42; a" 0 "42")
check(--run "let i = 0; let a: (i32,).(i) = 42; a" 1 "compile-time constant")

check(--run "use T = (x:i32, y:bool); const T::y == 1" 0 "true")
check(--run "use T = (x:i32, y:bool); const (T.x == T.0)" 0 "true")
check(--run "use T = (x:i32, y:bool); use i = 1; const (T.i == bool)" 0 "true")
check(--run "use S = struct { a:i32; use alias = a; }; let x = S{42}; x.alias" 0 "42")
check(--run "use S = struct { a:i32 }; let mut x = S{1}; let y = S{6}; x.a = 4; x.a * 10 + y.a" 0 "46")
check(--run "struct I { a:i32 }; struct O { item:I }; let mut x = O{I{1}}; x.item.a = 42; x.item.a" 0 "42")
check(--run "struct I { a:i32 }; struct O { item:I }; let x = O{I{1}}; x.item.a = 42;" 1 "immutable region")
check(--run "struct S { a:i32 }; let x:S; x.a = 42; x.a" 0 "42")
check(--run "struct S { a:i32 }; let x:S; x.a = 1; x.a = 42;" 1 "immutable region")
check(--run "use S = struct { a:i32; }; let x:S; const x.a == x.S::a" 0 "true")
check(--run "use S = struct { a:i32; }; let x = S{1}; let y = S{1}; const (x.a == y.a)" 0 "false")
check(--run "use S = struct { a:i32; }; let x = S{1}; let y = S{1}; x.a == y.a" 0 "true")
check(--run "use S = struct { a:i32; }; let x:S; x.a" 1 "uninitialized region")
check(--run "use S = struct { let mut a:i32 = 1; }; let x = S{}; x.a = 2;" 1 "immutable region")
check(--run "use S = struct { a:i32 = 42; }; use T = struct { field:S }; let x = T{S{}}; x.field._::a" 0 "42")
check(--run "const ({ let x:struct { a:i32 } = _{42}; x._::a })" 0 "42")
check(--run "use S = struct { a:i32; }; let x = S{true}; x.a" 1 "struct field initializer type mismatch")
check(--run "use S = struct { a:i32; }; let x = S{1, 2}; x.a" 1 "too many struct initializer arguments")
check(--run "use S = struct { a:i32; }; use T = struct { b:i32; }; let x = S{1}; x.T::b" 1 "dot operand is not a field")

check(--run "struct S { static st:i32 = 42, a:bool, }; let x = S{false}; if (const x.st == S::st) x.st else 0" 0 "42")
check(--run "struct S { static mut st:i32 = 0, a:i32 }; use bump = fn():() { S::st = S::st + 1; }; let x = S{1}; let y = S{2}; bump(); x.st = y.st + 41; S::st" 0 "42")
check(--run "struct S { static st:i32 = 1 }; S::st = 2;" 1 "immutable region")
check(--run "struct S { static st:i32 = 1 }; const (S::st + 1)" 1 "compile-time constant")
check(--run "struct S { static st:i32 }; 0" 1 "static region requires a scalar constant initializer")
check(--run "struct S { static st:i32 = 42 }; { 1 / 0; let x:S; x }.st" 0 "42")

check(--run "assert(true); assert(1 + 2 == 3); 42" 0 "42")
check(--run "use expect = assert; expect(false)" 1 "assertion failed")
check(--run "const ({ assert(false); 42 })" 1 "fn calls are only allowed at runtime")
check(--emit-vm "const { assert_const<6 * 7 == 42>; }; 42" 0 "slots 0\nconst.i32 42\nret.i32")
check(--emit-vm "use check = assert_const; check<false>;" 1 "assertion failed")
check(--run "assert_const<42>;" 1 "assert_const requires bool")
check(--run "assert(1)" 1 "argument type mismatch")
check(--run "assert()" 1 "wrong argument count")
check(--run "let mut n = 0; assert({ n = n + 1; n == 1 }); n" 0 "1")
check(--run "if 1 + 1 == 2 { 42 } else { 1 / 0 }" 0 "42")
check(--run "if !true { 0 } else { if false { 1 } else { 42 } }" 0 "42")
check(--run "let flag = true; if flag 42 else 0" 1 "expected '[{]' to start an if branch")
check(--run "if true { 42 } else { missing }" 1 "unknown name")
check(--run "let mut n = 0; while n < 42 { n = n + 1; }; n" 0 "42")
check(--run "let mut n = 0; while(n < 42) { n = n + 1; } else n" 0 "42")
check(--run "const ({ let mut n = 0; while n < 42 { n = n + 1; } else { n } })" 0 "42")
check(--run "const (while false { assert(false); } else { 42 })" 0 "42")
check(--run "let mut n:i32; while false { n = 1; }; n" 1 "uninitialized region")
check(--run "let n:i32; while true { n = 1; }" 1 "loop can initialize an immutable region more than once")
check(--run "const (while true {})" 1 "compile-time loop exceeded its iteration limit")
check(--run "let n:i64 = 4294967296; n + 1i64" 0 "4294967297")
check(--run "use f = fn(x:i64):i64 => x * 2i64; f(4294967296)" 0 "8589934592")
check(--run "struct S { static mut n:i64 = 4294967296, a:i64 }; let x = S{4294967297}; x.st" 1 "unknown member 'st'")
check(--run "struct S { static mut st:i64 = 4294967296, a:i64 }; let x = S{4294967297}; x.st = x.a; S::st" 0 "4294967297")
check(--run "assert(9223372036854775807i64 > -9223372036854775808i64); 42" 0 "42")
check(--run "9223372036854775807i64 + 1i64" 1 "i64 overflow")
check(--run "const (-9223372036854775808i64 / -1i64)" 1 "i64 overflow")
check(--run "const (-9223372036854775808i64 % -1i64)" 0 "0")
check(--run "9223372036854775808i64" 1 "invalid i64 literal")
check(--run "1i64 + 1" 1 "arithmetic operand types differ")

check(--run "use f = fn(n:i32):i32 { if(n == 0) return 42; 0 }; f(0)" 0 "42")
check(--run "use f = fn():i32 { return 42; }; f()" 0 "42")
check(--run "use f = fn():i32 { 40 + { if(true) { return 42; }; 2 } }; f()" 0 "42")
check(--run "use f = fn(n:i32):i32 { let x:i32; if n == 0 { return 42; } else { x = n; }; x }; f(42)" 0 "42")
check(--run "use f = fn():i32 { return false; }; f()" 1 "control transfer result type mismatch")
check(--run "return 1" 1 "control transfer has no enclosing target")
check(--run "2 + { if(true) done 40; 0 }" 0 "42")
check(--run "const (2 + { if true { done 40 } else { 40 } })" 0 "42")
check(--run "let x:i32; { if true { x = 42; } else { x = 3; }; done; }; x" 0 "42")
check(--run "{ if(true) done true; 0 }" 1 "done result type differs")
check(--run "let mut n = 0; 2 + loop { n = n + 1; if(n == 40) break n; }" 0 "42")
check(--run "while true { break 42; } else { 0 }" 0 "42")
check(--run "while false { break 1; } else { 42 }" 0 "42")
check(--run "while true { break 1; }" 1 "control transfer result type mismatch")
check(--run "const ({ let mut n = 0; loop { n = n + 1; if(n < 42) continue; break n; } })" 0 "42")
check(--run "let mut n = 0; loop { n = n + 1; if(n < 42) continue; break n; }" 0 "42")
check(--run "let x:i32; loop { x = 42; break; }; x" 0 "42")
check(--run "break 1" 1 "control transfer has no enclosing target")
check(--run "const (loop {})" 1 "compile-time loop exceeded its iteration limit")

check(--run "use f = fn(b:bool):i32 { if b { return 42 } else { return 0 } }; f(true)" 0 "42")
check(--run "use Build = const { done i32; missing; }; let x:Build = 42; x" 0 "42")
check(--run "use Build = const { done i32 }; let x:Build = 42; x" 0 "42")

check(--run [=[use echo = fn(s:str):str => s; echo("中文")]=] 0 "中文")
check(--run [=[const (if "a\n" != "a\t" { "a\"b" } else { "" })]=] 0 "a\"b")
check(--run [=[struct S { static msg:str = "hello", value:str }; let x = S{"hello"}; assert(x.value == x.msg); x.msg]=] 0 "hello")
check(--run [=[let mut text:str = ""; text = "test//string"; assert(text == "test//string"); text]=] 0 "test//string")
check(--run [=["\x"]=] 1 "unknown string escape")
check(--run [=["abc]=] 1 "unterminated string literal")
check(--run [=["a" < "b"]=] 1 "incompatible comparison operands")
check(--run "let a:(bool, i32).(1i64) = 42; a" 0 "42")
check(--run "let a = (i32,).(4294967296i64); a" 1 "tuple position is out of range")
check(--run "let x:i32; loop { x = 42; continue; }" 1 "loop can initialize an immutable region more than once")

check(--run "struct Pair<T> { a:T, b:T }; let p:Pair<i32> = _{20,22}; p.a + p.b" 0 "42")
check(--run "use Make = form<T: ::Kinds::Type>: ::Kinds::Fn => fn(n:T):T => n; Make<i32>(42)" 0 "42")
check(--run "use f = fn():i32 => 42; form Call<F: ::Kinds::Fn>: ::Kinds::Expr => F(); Call<f>" 0 "42")
check(--run "use f = fn():i32 => 42; use call = const { { f() } }; call" 0 "42")
check(--run "use f = fn():i32 => 42; form Call<F: ::Kinds::Fn>: ::Kinds::Expr => F(); const (Call<f>)" 1 "fn calls are only allowed at runtime")
check(--run "use f = fn():bool => true; assert_const<f()>;" 1 "fn calls are only allowed at runtime")
check(--run "use Make = form<>: ::Kinds::Region => let:i32; use S = struct { use x = Make<>; use y = Make<>; use alias = x; }; let mut s = S{1,22}; s.alias = 20; s.x + s.y" 0 "42")
check(--run "use Make = form<>: ::Kinds::Region => let mut:i32 = 21; use a = Make<>; use b = Make<>; a = 42; a + b" 0 "63")
check(--run "use Base = form<>: ::Kinds::Literal => 40; struct S { n:i32 = Base<> + 2 }; let s = S{}; s.n" 0 "42")
check(--run "use I = form<T: ::Kinds::Type>: ::Kinds::Type => T; let x:I<I<i32>>=42; x" 0 "42")
check(--run "use I = form<N: ::Kinds::Literal>: ::Kinds::Literal => N; 1 < I<2>" 0 "true")
check(--run "use I = form<T: ::Kinds::Type>: ::Kinds::Type => T; const (I<(bool,i32)>.1 == i32)" 0 "true")
check(--run "assert_const<(2 > 1)>; 4>=3" 0 "true")
check(--run "assert_const<const i32 == i32>;" 0 "()")
check(--run "use both = fn(l:bool,r:bool):bool => if(l) r else false; both(1 < 2, 3 > 2)" 0 "true")
check(--run "use both = fn(l:bool,r:bool):bool => if(l) r else false; both(1 < 2, 3 >= -2)" 0 "true")
check(--run "use I = form<T: ::Kinds::Type>: ::Kinds::Type => T; use A = I(i32);" 1 "form application requires '<...>'")
check(--run "use f = fn(n:i32):i32 => n; f<42>" 1 "form application requires a form")

check(--run "use inc = fn(n:i32):i32 => n + 1; assert((40->inc->inc()) == 42);" 0 "()")
check(--run "use S = space { pub use add = fn(x:i32,y:i32):i32 => x + y; }; 40->S::add(2)" 0 "42")
check(--run "use times = fn(x:i32,y:i32):i32 => x * y; 2 + 3->times(10)" 0 "32")
check(--run "use f = fn(a:i32,b:i32):i32 => a * 10 + b; let mut x = 0; { x = x + 1; x }->f({ x = x + 1; x }) * 10 + x" 0 "122")
check(--run "use f = fn(n:i32):i32 => n; const 42->f" 1 "fn calls are only allowed at runtime")
check(--run "use f = fn(n:bool):bool => n; 42->f" 1 "argument type mismatch")
check(--run "const 42->" 1 "expected identifier")

check(--run "use F = form<A: ::Kinds::Literal,B: ::Kinds::Literal>: ::Kinds::Literal => const A + B; use G = form<A: ::Kinds::Literal,B: ::Kinds::Literal,C: ::Kinds::Literal>: ::Kinds::Literal => const A * B + C; 3^F<7>^G<4,2>" 0 "42")
check(--run "use S = space { pub use F = form<N: ::Kinds::Literal>: ::Kinds::Literal => N; }; assert((42^S::F) == 42); assert((42^S::F<>) == 42);" 0 "()")
check(--run "struct Box<T> { value:T }; let x:i32^Box = _{42}; x.value" 0 "42")
check(--run "use Make = form<T: ::Kinds::Type>: ::Kinds::Fn => fn(n:T):T => n; 42->(i32^Make)" 0 "42")
check(--run "use Choose = form<T: ::Kinds::Type>: ::Kinds::Type => T; const (i32,bool)^Choose.0 == i32" 0 "true")
check(--run "use Add = form<A: ::Kinds::Literal,B: ::Kinds::Literal>: ::Kinds::Literal => const A + B; 40^Add<2^Add<0>>" 0 "42")
check(--run "use Keep = form<N: ::Kinds::Literal>: ::Kinds::Literal => N; 41^Keep < 42" 0 "true")
check(--run "use Keep = form<T: ::Kinds::Type>: ::Kinds::Type => T; 42^Keep" 1 "form argument must be of kind 'type'")
check(--run "use Keep = form<T: ::Kinds::Type>: ::Kinds::Type => T; i32->Keep" 1 "form application requires '<...>'")
check(--run "use f = fn(n:i32):i32 => n; 42^f" 1 "form application requires a form")
check(--run [=[
const Answer = if true { 40 + 2 } else { 0 };
use Build = const { done i64; };
let number:Build = 4294967296;
assert(number == 4294967296i64);
use S = space { pub const answer = 21 * 2; };
assert(const Answer == S::answer);
const From = { const n = 40 + 2; n };
assert(From == 42);
]=] 0 "()")
check(--run "fn once():i32 { 1 } const now = once(); now" 1 "fn calls are only allowed at runtime")
check(--run [=[
const Answer = {
    use x = 20 + 22;
    assert_const<const x == 42>;
    if (x == 42) done x else done missing;
    0
};
use Choice = const { if true { i32 } else { str } };
let result:Choice = Answer;
result
]=] 0 "42")
check(--run [=[
fn read():i32 { 42 }
use Later = const { { read() } };
Later
]=] 0 "42")
check(--run "fn test():bool { true } const Choice = { if test() { 42 } else { 0 } }; Choice"
  1 "fn calls are only allowed at runtime")
check(--run "const Broken = { 1 / 0 }; Broken" 1 "division by zero")
check(--run "fn read():i32 { 42 } const Lost = { read(); 0 }; Lost"
  1 "fn calls are only allowed at runtime")

set(warning_source "${CMAKE_CURRENT_BINARY_DIR}/constscope_runtime_dependency.iss")
file(WRITE "${warning_source}" [=[
fn read():i32 { 42 }
use Deferred = const { read() + 1 };
Deferred
]=])
execute_process(COMMAND "${PROGRAM}" --run "${warning_source}"
  RESULT_VARIABLE warning_status OUTPUT_VARIABLE warning_out ERROR_VARIABLE warning_err)
if(NOT warning_status EQUAL 0 OR NOT warning_out STREQUAL "43\n" OR
   NOT warning_err MATCHES ":2:[0-9]+: warning: fn calls are only allowed at runtime")
  message(FATAL_ERROR "Expected deferred expression and nonfatal warning: ${warning_out}${warning_err}")
endif()
# Arrays use one length or index per bracketed step.
check(--run [=[
let mut grid:i32[3;2] = [[1,2],[3,4],[5,6]];
let copy = grid;
let row = 1i64;
grid[row;0] = 42;
assert(grid[row][0] == 42);
assert(copy[1;0] == 3);
grid[0] = [7,8];
grid
]=] 0 "[[7, 8], [42, 4], [5, 6]]")
check(--run "let a:i64[0] = []; a" 0 "[]")
check(--run [=[[["甲", "b\n"]][0]]=] 0 [=[["甲", "b\n"]]=])
check(--run "let list = [1,true];" 1 "array element type mismatch")
check(--run "let list:i32[3] = [1,2];" 1 "array initializer length mismatch")
check(--run "let list = [];" 1 "empty array initializer requires an array type")
check(--run "let list = [1,2]; list[0,1]" 1 "use ';' or successive brackets")
check(--run "let list = [1,2]; list[true]" 1 "array index requires an integer")
check(--run "let list = [1,2]; list[-1]" 1 "array index out of bounds")
check(--run "let mut list = [[1,2]]; list[0;2] = 42;" 1 "array index out of bounds")
check(--run "let list = [1,2]; list[0] = 42;" 1 "cannot modify immutable region")
check(--run "let mut list:i32[2]; list[0] = 42;" 1 "read of uninitialized region")
check(--run "let mut list = [1,2]; list = [42];" 1 "array initializer length mismatch")
check(--run "let mut list = [1,2]; list[{list = [3,4]; 0}] = 42; list" 0 "[42, 4]")
check(--run "fn make():i32[2] { [1,42] } fn pick(a:i32[2]):i32 { a[1] } pick(make())" 0 "42")
check(--run "struct S { a:i32[2] = [1,42] }; let s = S{}; s.a[1]" 0 "42")
check(--run "const chosen = [1,42][1]; chosen" 0 "42")
check(--run "const array = [[20,22]]; array[0;0] + array[0;1]" 0 "42")
check(--run "const ({ let mut a = [0]; a[0] = 42; a[0] })" 0 "42")
check(--run "const [1,2][2]" 1 "array index out of bounds")

check(--run [=[
let x:struct S { a:i32 } = S{42};
let y:S = _{7};
assert(x.a == 42);
y.a
]=] 0 "7")
check(--run "{ let x:struct S { a:i32 } = S{42}; x.a }; let y:S;" 1 "unknown name 'S'")

# Adjacent groups and semicolons preserve the order of nested calls.
check(--run [=[
fn number(a:i32; b:i32; c:i32):i32 { (a * 10 + b) * 10 + c }
assert(number(4)(2)(1) == number(4;2;1));
let mut calls = 0;
let result = number({ calls = calls + 1; calls })({ calls = calls + 1; calls })
    ({ calls = calls + 1; calls });
assert(calls == 3);
result
]=] 0 "123")
check(--run [=[
form Sum<A: ::Kinds::Literal; B: ::Kinds::Literal; C: ::Kinds::Literal>: ::Kinds::Literal => const A + B + C;
assert_const<Sum<10><20><12> == Sum<10;20;12>>;
assert_const<10^Sum<><20><12> == 42>;
form Outer<N: ::Kinds::Literal>: ::Kinds::Form => form<M: ::Kinds::Literal>: ::Kinds::Literal => const N + M;
assert_const<(Outer<20>)<22> == 42>;
Sum<10><20><12>
]=] 0 "42")
# Numeric types share range checking and operations across eval and ISVM.
check(--run [=[
assert_const<127i8 + -128i8 == -1i8>;
assert_const<-32768i16 < 32767i16>;
assert_const<255u8 - 1u8 == 254u8>;
assert_const<(65535u16 > 0u16)>;
assert_const<(4294967295u32 > 0u32)>;
assert_const<(18446744073709551615u64 > 0u64)>;
assert_const<-9223372036854775808isize < 0isize>;
assert_const<(18446744073709551615usize > 0usize)>;
assert_const<1.5f32 + 2.25f32 == 3.75f32>;
assert(18446744073709551615u64 > 0u64);
assert(-32768i16 / 2i16 == -16384i16);
assert(1.5f32 + 2.25f32 == 3.75f32);
assert(1e2 + 2.5 == 102.5);
assert(0.0 == -0.0);
assert(0.0 / 0.0 != 0.0 / 0.0);
18446744073709551615u64
]=] 0 "18446744073709551615")
check(--run "128i8" 1 "invalid i8 literal")
check(--run "const 127i8 + 1i8" 1 "i8 overflow")
check(--run "255u8 + 1u8" 1 "u8 overflow")
check(--run "0u32 - 1u32" 1 "u32 overflow")
check(--run "18446744073709551616u64" 1 "invalid u64 literal")
check(--run "1.0i8" 1 "invalid i8 literal")
check(--run [=[
let inferred:i32 = 1_000;
let values = [0, 1_001];
assert(values[0_1] == inferred + 1);
assert((0, 42).0_1 == 42);
assert_const<-2_147_483_648i32 < -1_000i32>;
assert_const<1_000.2_50e-0_2f64 == 10.0025f64>;
assert_const<concept { 1_000 => patt 1000 }!>;
18_446_744_073_709_551_615u64
]=] 0 "18446744073709551615")
foreach(invalid IN ITEMS "1__000" "1_" "1_u64" "1_.0" "1.2_e3" "1e_2" "1e+_2" "1e2_")
  check(--run "${invalid}" 1 "numeric separator '_' must be between decimal digits")
endforeach()
check(--run "18_446_744_073_709_551_616u64" 1 "invalid u64 literal")
check(--run "3.5e38f32" 1 "invalid f32 literal")
check(--run "1u8 + 1u16" 1 "arithmetic operand types differ")
check(--run [=[
fn twice(value:f32):f32 { value * 2f32 }
struct S { static mut value:u8 = 10 };
S::value = S::value + 1u8;
assert(S::value == 11u8);
let mut a:f32[2usize] = [1.25,2.5];
a[0u16] = twice(a[1u32]);
a
]=] 0 "[5, 2.5]")
check(--run "let a = [1,2]; a[18446744073709551615usize]" 1 "array index out of bounds")

# Composite values share the same checked storage and calling conventions.
file(READ "${CMAKE_CURRENT_LIST_DIR}/../../examples/composite/composite_values.iss" composite_example)
check(--run "${composite_example}" 0 "()")
check(--run [=[
use T = (left:i64, right:bool, end:());
fn make():T { (42, true, ()) }
let mut result = make();
result.end = ();
assert(result.right);
result.left
]=] 0 "42")
check(--run "const ({ let mut t = (20, 0); t.1 = 22; t.0 + t.1 })" 0 "42")
check(--run "const struct { v:(i32, bool) = (42, true) } == struct { v:(i32, bool) = (42, true) }" 0 "true")
check(--run "struct P { v:i32 }; fn copy(a:P[1]):P { a[0] } let p = copy([P{42}]); p.v" 0 "42")
check(--run "let list = [0,20,22]; let view = list[..][1..]; view[0] + view[1]" 0 "42")
check(--run "const ({ let a = [10,42,30]; a[1..2][0] })" 0 "42")
check(--run "let a = [1,2]; let s = a[1..0];" 1 "slice bounds out of range")
check(--run "let a = [1,2]; let s = a[..1]; s[1]" 1 "array index out of bounds")
check(--run "let a = [1,2]; let mut s = a[..1]; s[0] = 4;" 1 "assignment requires a region")
check(--run "use empty = let:(); empty = ();" 1 "cannot assign to a region without storage")
check(--run "let mut a = [10,20]; let p = &mut a[1]; a = [0,40]; *p = 42; a[1]" 0 "42")
check(--run "struct P { n:i32 }; let mut p = P{0}; let ref = &mut p; ref.n = 42; p.n" 0 "42")
check(--run "let a = 0; let p = &a; *p = 3;" 1 "immutable region through pointer")
check(--run "let mut a = 42; let p: i32* = &a; *p" 0 "42")
check(--run "let mut a = 0; let p = &a; *p = 3;" 1 "immutable region through pointer")
check(--run "let mut a = 0; let p: mut i32* = &a;" 1 "incompatible region initializer")
check(--run "let a = 0; &mut a" 1 "mutable address requires a writable place")
check(--run "let a = 0; a^&mut" 1 "mutable address requires a writable place")
check(--run "let mut a = 42; let p = &a; &mut *p" 1 "mutable address requires a writable place")
check(--run "let mut a = 42; let p = &mut a; let q = &*p; *q = 0" 1 "immutable region through pointer")
check(--run "let a = 0; let mut p = &a; let q = &mut p; **q = 3;" 1 "immutable region through pointer")
check(--run "let mut a = 0; let p = &mut a; let q = &p; *q = &mut a;" 1 "immutable region through pointer")
check(--run "struct S { x: i32 }; let s = S{42}; let p = &s; p.x = 0;" 1 "immutable region through pointer")
check(--run "use Bad = i32 mut*;" 1 "mut must qualify the target of a pointer")
check(--run "use Bad = mut*^i32;" 1 "mut must qualify the target of a pointer")
check(--run "let a:i32; a = 42; let p = &a; let q = &*p; *q" 0 "42")
check(--run "let a:i32; let p = &a;" 1 "taking an address requires an initialized place")
check(--run "let mut a:i32; let p = &mut a; *p = 42;" 1 "taking an address requires an initialized place")
check(--run "let c = true; let n:i32; if c { n = 42; } else { n = 0; }; *(&n)" 0 "42")
check(--run "let c = true; let n:i32; if c { n = 42; }; let p = &n;" 1 "taking an address requires an initialized place")
check(--run "fn make():i32[1] { [42] } &make()[0]" 1 "address requires a place")
check(--run "let p = { let local = 42; done &local; }; *p" 1 "pointer escapes the scope")
check(--run "fn make():i32* { let n = 42; return &n; } let p = make(); *p" 1 "escape its region's lifetime")
check(--run [=[
let mut other = 0;
let mut ptr = &other;
let mut i = 0;
while i < 2 {
    let mut local = 42;
    if i == 1 { *ptr; };
    ptr = &local;
    i = i + 1;
    continue;
};
]=] 1 "pointer escapes into storage")
check(--run "use E = enum { a }; fn f():i64 { match E::a() { a => { done 42; } } } f()" 0 "42")
check(--run "use E = enum { a, b }; match E::a() { a => 42 }" 1 "non-exhaustive match")
check(--run "use E = enum { a, b }; use Alias = E::a; match E::a() { a => 0, Alias => 42, _ => 1 }" 1 "duplicate match variant")
check(--run "use Invalid = patt (as x, as x);" 1 "duplicate pattern capture")
check(--run "fn f(x: i32): i32 { match x { (0 as a) | (_ as b) => 1 } } f(0)" 1 "runtime pattern alternatives must capture the same names")
check(--run "use Invalid = patt: (((0 as x) | (1 as y)), as y);" 1 "duplicate pattern capture")
check(--run "use Invalid = patt (_: i32);" 1 "write 'as:' before a pattern constraint")
check(--run "use patt: (as x, 0) = (42, 1);" 1 "use destructuring pattern did not match")
check(--run "let patt (0, as x) = (42, 1);" 1 "let pattern must match every value of the type")
check(--run "use S: patt { ... } = 42;" 1 "binding does not match its pattern")
check(--run "use Invalid = patt { as leaked; };" 1 "scope patterns cannot capture contents")
check(--run "use Invalid = patt const { ...; as leaked };" 1 "scope patterns cannot capture contents")
check(--run "use Invalid = patt struct { use x = _; use x = _; };" 1 "duplicate pattern binding 'x'")
check(--run "use Invalid = patt struct { 0: _ };" 1 "expected")
check(--run "use Invalid = patt (use part = 0; ...);" 1 "expected")
check(--run "use Invalid = patt [..., 1, ..?];" 1 "unordered pattern cannot contain ordered gaps")
check(--run "use Invalid = patt ((as x): as x, ...);" 1 "duplicate pattern capture")
check(--run "struct S { x: i32 }; let patt struct { use x = _; ... } = S{42};" 1 "binding pattern requires a compile-time type")
check(--run "concept { unknown => i32 }!" 1 "unknown name 'unknown'")
check(--run "use Outer = space { pub use Inner = space {}; }; assert_const<!concept { Outer::Inner::missing => invalid_rhs }!>" 0 "()")
check(--run "space Empty {}; form Broken<> => Empty::missing; concept Check { Broken<> => i32 }; assert_const<!Check!>" 1 "unknown member 'missing'")
check(--run "space Empty {}; concept Check { (space { pub use broken = Empty::missing; })::broken => i32 }; assert_const<!Check!>" 1 "unknown member 'missing'")
check(--run "space Empty {}; form Broken<> => Empty::missing; concept Check { Broken<> => i32 }; concept { Check => patt concept { (as Subject) => _ } }!" 1 "unknown member 'missing'")
check(--run "form Broken<> => missing; concept Check { 42 <=> Broken<> }; concept { Check => patt concept { _ <=> (as Right) } }!" 1 "unknown name 'missing'")
check(--run "space Empty {}; concept Check { Empty::missing => i32 }; concept { Check => patt concept { (as Subject) => _ } }!" 0 "false")
check(--run "concept Check { missing => i32 }; concept { Check => patt concept { (as Subject) => _ } }!" 0 "false")
check(--run "space Empty {}; form Broken<> => Empty::missing; concept Check { Broken<> => i32 }; concept { Check => patt concept { _ => i32 } }!" 0 "true")
check(--run "form Wrong<X: patt _> => 42; concept { 0 => Wrong }!" 1 "constraint form must return a concept or comptime bool")
check(--run "use E = enum { a, b }; match E::a() { a => false, _ => 42 }" 1 "match arm result type mismatch")
check(--run "use E = enum { absent, value(i32) }; const match E::value(42) { value(as x) => x, _ => 0 }" 0 "42")
check(--run [=[
use E = enum { absent, value(i32) };
fn pick(count:mut i32*):E {
    *count = *count + 1;
    E::value(42)
}
let mut count = 0;
let result:i32;
match (pick(&mut count)) {
    absent => { result = 0; },
    value(as x) => { result = x; },
};
assert(count == 1);
result
]=] 0 "42")
check(--run "use U = union { byte:u8, word:u32 }; let mut u:U; u.byte = 1u8; u.word" 1 "uninitialized union bytes")
check(--run "use U = union { byte:u8, flag:bool }; let u = U{byte: 2}; u.flag" 1 "invalid union member representation")
check(--run "use U = union { byte:u8, word:u16 }; let mut a = [U{word: 256}]; a[0].byte = 42; a[0].word" 0 "298")
check(--run "use U = union { byte:u8, word:u16 }; const ({ let mut u:U; u.word = 256; u.byte = 42; u.word })" 0 "298")
check(--run "use U = union { byte:u8, word:u16 }; let mut u = U{word: 256}; let p = &mut u; p.byte = 42; u.word" 0 "298")
check(--run [=[
union U { byte:u8, word:u16 }
struct P { value:U }
let mut values = [P{U{word: 256}}];
let whole = &mut values[0].value;
whole.byte = 41u8;
values[0].value.byte++;
assert(whole.word == 298u16);
values[0].value.word = 512u16;
assert(whole.byte == 0u8);
whole.word = 42u16;
values[0].value.word
]=] 0 "42")
check(--run "union U { word:u16 }; let mut u = U{word: 42}; let p = &mut u.word;" 1 "cannot take an ordinary pointer to a union member")
check(--run "let mut a = [42]; let p = &mut a; let q = &(*p)[0]; *q" 0 "42")
check(--run "union U { byte:u8, word:u16 } let u = U{byte: 1u8}; let p = &u.word;" 1 "cannot take an ordinary pointer to a union member")
check(--run "use Q = ((i32,i64),bool); const Q.0.1 == i64" 0 "true")

# Scoped initialization, local bindings and checked updates.
foreach(example IN ITEMS composite/construction_scope basics/operators)
  file(READ "${CMAKE_CURRENT_LIST_DIR}/../../examples/${example}.iss" scoped_example)
  check(--run "${scoped_example}" 0 "()")
endforeach()
check(--run "struct P { x:i32, y:i32 }; let p = P{20, _.x+22}; p.y" 0 "42")
check(--run "struct P { x:i32=21, y:i32 }; let p = P{y:.x+1,x:42}; p.y" 1 "read of uninitialized region")
check(--run "struct P { x:i32=21, y:i32 }; let p = P{if false { .x=10; }; y:21 }; p.x+p.y" 0 "42")
check(--run "struct P { x:i32=21, y:i32 }; let p = P{if true { .x=10; }; y:32 }; p.x+p.y" 0 "42")
check(--run "struct P { x:i32=21, y:i32 }; const ({ let p = P{if false { .x=10; }; y:21 }; p.x+p.y })" 0 "42")
check(--run "struct P { x:i32, use alias=x; }; let mut p=P{x:20, alias:22}; p.x" 1 "already be initialized")
check(--run "struct P { static mut count:i32=0, x:i32 }; let p = P{count:20, x:22};" 1 "field of the current instance")
check(--run "struct P { x:i32, y:i32 }; let p=P{x:20}; p.y=22; p.x+p.y" 0 "42")
check(--run "struct P { x:i32, y:i32 }; let p=(P{x:20}); p.y=22; p.x+p.y" 0 "42")
check(--run "struct Q { x:i32 }; struct P { x:i32, q:Q }; let p=P{x:1,q:Q{x:42}}; p.q.x" 0 "42")
check(--run "struct Q { x:i32 }; struct P { x:i32, q:Q }; let p=P{x:1,q:Q{x:.x}}; p.q.x" 1 "read of uninitialized region")
check(--run "use U = union { byte:u8 }; let b = U{byte: .byte}; b.byte" 1 "read of uninitialized union bytes")
check(--run [=[
struct Coordinate { value:i32 }
struct Point { coordinate:Coordinate, alias:i32* }
let mut point = Point{
    _.coordinate.value = 20;
    let whole = &_.coordinate;
    let part = &_.coordinate.value;
    alias: part;
    assert(whole.value == 20);
};
point.coordinate.value = 42;
*point.alias
]=] 0 "42")
check(--run [=[
struct Pair { first:i32, second:i32 }
let pair = Pair{ _.first = 20; let p = &_.first; _.second = *p + 2; };
pair.second
]=] 0 "22")
check(--run [=[
struct Pair { first:i32, second:i32 }
let pair = Pair{ _.first = 20; let p = &_; _.second = 22; };
]=] 1 "taking an address requires an initialized place")
check(--run ".x" 1 "no construction subject")
check(--run "let mut x=20; use { a=10,b=12 } in x+=a+b; x" 0 "42")
check(--run "let mut x=20; use a=22 in x+=a; a" 1 "unknown name")
check(--run "let a=1 in a+=1;" 1 "cannot modify immutable region")
check(--run "let mut x=20; use S=space { pub use addend=22; }; use S::* in x+=addend; x" 0 "42")
check(--run "let mut x=20; fn plus(a:i32):i32 { a+22 } in x=plus(x); x" 0 "42")
check(--run "let v={ use a=42 in done a; }; v" 0 "42")
check(--run "use C=const { use a=42 in done a; }; C" 0 "42")
check(--run "use F=form<X: ::Kinds::Literal>: ::Kinds::Literal => X; const F<const 8 >> 1> + F<F<38>>" 0 "42")
check(--run "let a=2; assert(-a == -2); let mut b=16u8; b >>= 2; b <<= 1; b xor= 34u8; b" 0 "42")
check(--run "let mut x = 255u8; ++x" 1 "u8 overflow")
check(--run "let mut x = -128i8; x--" 1 "i8 overflow")
check(--run "let mut x:i32; x++" 1 "initialized")
check(--run "1u32 << 32" 1 "shift count out of range")
check(--run "const (1u32 >> -1)" 1 "shift count out of range")
check(--run "const ({let mut a=[10,22]; let mut i=0; a[i++] += a[1]; a[0]+i})" 0 "33")
check(--run "const ({let mut x=20; x++ + ++x})" 0 "42")
check(--run "let mut x=20; x^++ + ++^x" 0 "42")
check(--run "let mut x=21; x += x++; x" 0 "42")
check(--run "let mut a=[19,21]; let mut i=0; a[i++] += { a[1]++; 1 }; a[0]+a[1]" 0 "42")
check(--run [=[
fn identity(p:mut i32[2]*, state:mut i32*):mut i32[2]* {
    *state = 1;
    p
}
let mut state = 0;
let mut row = [20,21];
(*identity(&mut row, &mut state))[state] += 1;
row[0]+row[1]
]=] 0 "42")

# Bindings refer to entities acquired at the time of each declaration.
check(--run [=[
let a:i32 = 42;
use old: ::Kinds::Region = a;
let a:str = "some";
assert(a == "some");
use a:_= old;
use a:i32 = a;
a
]=] 0 "42")
check(--run "let n:_=42; n" 0 "42")

# Every parameter group is called separately, including through stored fn values.
check(--run [=[
form Identity<T: ::Kinds::Type; K: ::Kinds::Type> => fn(value:T; unused:K) => value;
let choose = if false { Identity<i32;bool> } else { fn(a:i32; b:bool) { return a + 2; return false; } };
fn apply(f:fn(i32; bool):i32) { f(40)(true) }
let table = [choose, Identity<i32><bool>];
let verify = assert;
verify(apply(table[0]) == 42);
table[1](42; false)
]=] 0 "42")
check(--run "use S = space { pub fn go() { target() } fn target() { 42 } }; S::go()" 0 "42")
check(--run "use S = space { pub fn cycle() { cycle() } }; S::cycle()" 1 "recursive fn requires an explicit result type")
check(--run "fn select(flag:bool) { if flag { return 42; }; false } select(true)" 1 "fn result type mismatch")
check(--run "fn make() => fn(n:i32) => n; let f = make(); f(42)" 0 "42")
check(--run "let f = fn(n:i32) => n; const f(42)" 1 "fn calls are only allowed at runtime")

# Reversed indices are evaluated from their expanded order.
check(--run [=[
let grid:i32[2;3] = [[0,0,0],[0,0,42]];
assert_const<const i32^[3;2] == (i32[3])[2]>;
let mut n = 1;
grid^[n++;n++]
]=] 0 "42")
check(--run "use U = union { member:u8 }; U{member = 42u8}" 1 "unknown name 'member'")

# An inner ordinary scope can be selected for runtime use.
check(--run [=[
fn answer() { 42 }
use selected = const if (true) {{ answer() }} else { 0 };
assert(selected == 42);
use retained = const { if (true) {{ answer() }} else { 0 } };
retained
]=] 0 "42")
check(--run "const if true { 42 } else { 1 / 0 }" 0 "42")

check(--run "use 40 + 2 as first; let first as value:i32; value" 0 "42")
check(--run "let mut value = 20; let 21 as delta in value += delta; value + 1" 0 "42")

check(--run [=[
use Shape = struct { item:i32; use first = item; item:str; };
let value = Shape{42, "second"};
assert(value.item == "second");
value.first
]=] 0 "42")

check(--run "form F<T: ::Kinds::Type> => T; use F<i32> as T; use T* as Ptr; let n:T = 42; let p:Ptr = &n; *p" 0 "42")

# Alternate spellings still perform the same semantic and runtime checks.
check(--run "let f = fn(a:i32; b:i32) => a + b; f(20)(true)" 1
  "argument type mismatch")
check(--run "let apply:fn(i64):i32 = fn(x:i32) => x;" 1
  "incompatible region initializer")
check(--run "form F<X: ::Kinds::Literal; Y: ::Kinds::Type> => Y; use T = F<1><2>;" 1
  "form argument must be of kind 'type'")
check(--run "form F<X: ::Kinds::Literal; Y: ::Kinds::Literal> => const X + Y; F<1,2>" 1
  "wrong form argument count")
check(--run "fn f(a:i32; b:i32) => a + b; f(20,22)" 1 "wrong argument count")
check(--run "let x:i32; let f = fn() => x; f()" 1 "capture requires an initialized")
check(--run "fn f(flag:bool) { if flag { return; }; 42 } f(false)" 1
  "fn result type mismatch")
check(--run "while false { break 42; } else { false }" 1
  "control transfer result type mismatch")
check(--run "let mut result = 0; use outer=20 in let 22 as local in result = outer + local; local" 1
  "unknown name 'local'")
check(--run "struct Box { value:i32; use other=value; }; let box=Box{_.value=20;other:22};" 1
  "field may already be initialized")
check(--run "let t:(i32, bool) = (42, 1);" 1 "tuple component type mismatch: expected bool, found i32")
check(--run "let grid:i32[2;3] = [[1,2],[3,4],[5,6]];" 1
  "array initializer length mismatch")
check(--run "let grid = [[20,22]]; grid^[0;1]" 1 "array index out of bounds")
check(--run "let x = [1,2]; x^[..1]" 1 "cannot reverse slice bounds")
check(--run "let x:(i32 | i64) = 42;" 1 "ambiguous numeric literal in sum")
check(--run "let x:(i32 | str) = false;" 1 "value type is not an alternative of the sum")
check(--run "let x:(i32 | str) = 42; match x { i32(as n) => n }" 1 "non-exhaustive match")
check(--run "let x:(i32 | str) = 42; match x { bool(_) => 0, _ => 42 }" 1
  "match pattern cannot match the subject type")
check(--run "use X = i32 | 42;" 1 "requires two types to construct a sum")
check(--run "use X = |i32, 42|;" 1 "requires two types to construct a sum")
check(--run "use X = |i32, str;" 1 "expected ',' or '|' after sum alternative")
check(--run "let x: i32[2] = [0 => 1, 0: 2];" 1 "duplicate array initializer index")
check(--run "let x: i32[2] = [2 => 1, _ => 0];" 1 "array initializer index out of bounds")
check(--run "let x: i32[2] = [0 => 1];" 1 "array initializer leaves positions uninitialized")
check(--run "let x: i32[2] = [_ => 1, _ => 2];" 1 "duplicate array default")
check(--run "enum E { a }; enum F { z }; let x: i32[E] = [F::z => 1];" 1
  "array initializer key requires a variant of enum")
check(--run "enum E { a }; enum F { z }; let x: i32[E] = [a => 1]; x[F::z()]" 1
  "array index requires a variant or value of enum")
check(--run "enum E { a }; let x: i32[E] = [a => 1]; x[0]" 1
  "array index requires a variant or value of enum")
check(--run "use P = patt |i32, ...|;" 1 "for extra sum alternatives")
check(--run "use P = patt |..?|;" 1 "sum pattern with no candidates")
check(--run "use P = patt |i32, ..?, ...|;" 1 "unordered rest must be last")
check(--run "struct S { x: i32, use alias = x; }; use P = patt S { _.x = _; _.S::alias = _; };" 1 "constructor pattern names the same field twice")
check(--run "struct S { x: i32 }; struct T { y: i32 }; use P = patt S { _.T::y = _; };" 1 "constructor pattern target must be a field of its struct type")
check(--run "match 5 { fn(...) | fn(...) { ... } => 0, _ => 42 }" 1 "match pattern cannot match the subject type")
check(--run "let patt [as x] = [20,22];" 1 "let pattern must match every value of the type")
check(--run "let patt [42] = [42];" 1 "let pattern must match every value of the type")
check(--run "use patt [_, ... , as last] = [20,22]; last" 0 "22")
check(--run "struct S { x:i32, y:i32 }; use P = patt S { absent: _, ... };" 1
  "unknown instance field 'absent'")
check(--run "struct S { x:i32; use alias = x; }; use P = patt S { x: _, alias: _, ... };" 1
  "struct pattern names the same field twice")
check(--run "struct S { x:i32, y:i32 }; let patt S { x: as x } = S{20,22};" 1
  "let pattern must match every value of the type")
check(--run "fn addr():i32* { let local = 42; &local } *addr()" 1
  "pointer escapes the scope")

check(--run "use pattern = 42; pattern" 0 "42")
check(--run "space S { pub form F<> {}; }; use let=S;" 1 "space member 'F' cannot initialize a region")
check(--run "use P = pattern _;" 1 "expected")
check(--run "#[legacy_pattern = true]\nuse P = pattern _; assert_const<concept { 42 => P }!>; 42" 0 "42")
check(--run "let mut r: i32 = 42; assert_const<concept { r => patt let mut: i32 = 42 }!>; assert_const<!concept { r => patt let mut: i32 }!>; r" 0 "42")
check(--run "use P = fn(value: i32, bool): i32; assert_const<concept { P => patt fn(_: _ ...): _ }!>; assert_const<!concept { P => patt fn((_ as: ::Kinds::Name): _ ...): _ }!>; 42" 0 "42")
check(--run "use A = fn(i32, i32 ...): i32; use B = fn(i32, i32): i32; assert_const<const A != B>; assert_const<!concept { A => patt fn(i32, i32): i32 }!>; 42" 0 "42")

check(--run [=[fn next(): i32 {
    static let mut ticks: i32 = 40;
    ticks += 1;
    ticks
}
assert(next() == 41);
next()]=] 0 "42")
check(--run "const { static let count: i32 = 42; done count; }" 1 "static declaration requires a runtime scope")
check(--run "fn invalid(n: i32) { static let count: i32 = n; count }; invalid(42)" 1 "compile-time constant")
check(--run "const match i32 { bool => 42 }" 1 "no matching compile-time arm")
check(--run "let input = [1, 2]; match input { [2, ..?] => 42, _ => 0 }" 1
      "runtime sequence pattern requires statically determined positions")
check(--run "let input = [1, 2]; match input { [..., 2, ...] => 42, _ => 0 }" 1
      "runtime sequence pattern requires statically determined positions")
check(--run "match 2 { use n = 2; _ => 42 }" 1 "expected")
check(--run "match true { patt:i32: _ => 42, _ => 0 }" 1 "match pattern cannot match the subject type")
check(--run "const match [1, 2, 3] { [as first, 1, ..?] => first }" 0 "2")

check(--run [=[fn next_in_space(): i32 {
    space Outer { pub space Inner { pub static mut ticks: i32 = 40; }; }
    Outer::Inner::ticks += 1;
    Outer::Inner::ticks
}
assert(next_in_space() == 41);
next_in_space()]=] 0 "42")
