;; Daylight app ABI 1. The host owns the page and delivers button actions.
(module
  (import "daylight_v1" "ui_number" (func $number (param i32)))
  (import "daylight_v1" "ui_button" (func $button (param i32 i32 i32)))
  (memory (export "memory") 1 1)
  (data (i32.const 0) "Count")
  (global $count (mut i32) (i32.const 0))
  (func (export "dl_start")
    (call $number (global.get $count))
    (call $button (i32.const 1) (i32.const 0) (i32.const 5)))
  (func (export "dl_event") (param $kind i32) (param $id i32)
    (if (i32.and (i32.eq (local.get $kind) (i32.const 1))
                 (i32.eq (local.get $id) (i32.const 1)))
      (then
        (if (i32.lt_s (global.get $count) (i32.const 2147483647))
          (then (global.set $count (i32.add (global.get $count) (i32.const 1)))))
        (call $number (global.get $count)))))
  (func (export "dl_stop")))
