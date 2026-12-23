;; SPDX-License-Identifier: GPL-3.0-or-later
;; SPDX-FileCopyrightText: 2026 ImL1s
;; snap-sum.wat: the checksum of the saved memory, as text. snap-worker.ts holds the same module, assembled, in base64 (SUM):
;;   wat2wasm snap-sum.wat -o - | base64
;; Eight 64-bit lanes: for every 64 bytes, a += the word, then b += a. The lanes are kept in the memory "m" between two calls,
;; a at 0..63 and b at 64..127, so a sum can be made block by block; the bytes come from 65536 on. bench/snap-sum-test.mjs
;; compares it with a plain loop, and the base64 with this text where there is a wat2wasm (WABT).
(module
  (memory (export "m") 33)
  ;; from $p up to $end, a multiple of 64 bytes and at least 64
  (func (export "s") (param $p i32) (param $end i32)
    (local $a0 v128) (local $a1 v128) (local $a2 v128) (local $a3 v128)
    (local $b0 v128) (local $b1 v128) (local $b2 v128) (local $b3 v128)
    (local.set $a0 (v128.load offset=0 (i32.const 0)))
    (local.set $b0 (v128.load offset=64 (i32.const 0)))
    (local.set $a1 (v128.load offset=16 (i32.const 0)))
    (local.set $b1 (v128.load offset=80 (i32.const 0)))
    (local.set $a2 (v128.load offset=32 (i32.const 0)))
    (local.set $b2 (v128.load offset=96 (i32.const 0)))
    (local.set $a3 (v128.load offset=48 (i32.const 0)))
    (local.set $b3 (v128.load offset=112 (i32.const 0)))
    (loop $next
      (local.set $b0 (i64x2.add (local.tee $a0 (i64x2.add (local.get $a0) (v128.load offset=0 (local.get $p)))) (local.get $b0)))
      (local.set $b1 (i64x2.add (local.tee $a1 (i64x2.add (local.get $a1) (v128.load offset=16 (local.get $p)))) (local.get $b1)))
      (local.set $b2 (i64x2.add (local.tee $a2 (i64x2.add (local.get $a2) (v128.load offset=32 (local.get $p)))) (local.get $b2)))
      (local.set $b3 (i64x2.add (local.tee $a3 (i64x2.add (local.get $a3) (v128.load offset=48 (local.get $p)))) (local.get $b3)))
      (br_if $next (i32.lt_u (local.tee $p (i32.add (local.get $p) (i32.const 64))) (local.get $end))))
    (v128.store offset=0 (i32.const 0) (local.get $a0))
    (v128.store offset=64 (i32.const 0) (local.get $b0))
    (v128.store offset=16 (i32.const 0) (local.get $a1))
    (v128.store offset=80 (i32.const 0) (local.get $b1))
    (v128.store offset=32 (i32.const 0) (local.get $a2))
    (v128.store offset=96 (i32.const 0) (local.get $b2))
    (v128.store offset=48 (i32.const 0) (local.get $a3))
    (v128.store offset=112 (i32.const 0) (local.get $b3))))
