// 32 ビットどうしの積の足し算・引き算、浮動小数点の選択（2026-12-22）
	umull	x1, w2, w3
	smull	x30, w29, w28
	umaddl	x1, w2, w3, x4
	smaddl	x30, w29, w28, x27
	umsubl	x5, w6, w7, xzr
	smsubl	x8, wzr, w9, x10
	fcsel	s0, s1, s2, eq
	fcsel	d29, d30, d31, le
	fcsel	d3, d4, d5, hi
