// 桁上がりつきの足し算・引き算（2026-12-13。mbedTLS の bn_mul.h）
	.text
	adc x0, x1, x2
	adc w3, w4, w5
	adcs x7, x7, xzr
	adcs w0, wzr, w1
	sbc x9, x10, x11
	sbc w12, w13, w14
	sbcs x15, x16, x17
	sbcs wzr, w1, w2
	ngc x3, x4
	ngc w5, w6
	ngcs x7, x8
	ngcs w9, wzr
