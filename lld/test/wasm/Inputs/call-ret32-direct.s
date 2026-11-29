.functype ret32 (f32) -> (i32)

  .globl  call_ret32
call_ret32:
  .functype call_ret32 () -> (i32)
  f32.const 0x0p0
  call  ret32
  end_function
