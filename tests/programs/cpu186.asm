; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; uses an 80186 instruction; must stop with a clear message in 8086 mode
        org 100h
        push 1234h
        ret
