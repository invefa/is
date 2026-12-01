use twice = fn(value: i64): i64 => value * 2i64;

let base: i64 = 4_294_967_296;
assert(base == 4294967296i64);
assert(twice(base) == 8_589_934_592i64);
assert_const<4_294_967_296i64 * 2i64 == 8_589_934_592i64>;

let byte: u8 = 255;
assert(byte - 1u8 == 254u8);
use max_unsigned = 18_446_744_073_709_551_615u64;
assert_const<(max_unsigned > 9_223_372_036_854_775_807u64)>;
assert_const<max_unsigned == 18446744073709551615u64>;
assert_const<-32_768i16 < 0i16>;

let scale: f32 = 1.2_5;
assert(scale * 2f32 == 2.5f32);
assert_const<1e2 + 2.5 == 102.5>;
assert_const<1.2_5e+0_2 == 125.0>;

struct Message {
    text: str,
};
use select = fn(confirmed: bool, text: str): str =>
    if(confirmed) text else "待确认";

let message = Message{"已确认"};
let mut label = select(false, message.text);
assert(label == "待确认");
label = select(true, message.text);
assert(label == "已确认");
assert(label != "待确认");

const {
    use lines = "第一行\n第二行";
    assert_const<lines != "第一行\\n第二行">;
};
