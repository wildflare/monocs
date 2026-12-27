	fcvtzs w0, s1, #16
	fcvtzs x2, d3, #1
	fcvtzs x2, s3, #64
	fcvtzu w4, d5, #32
	fcvtzu x4, s5, #20
	scvtf s1, w2, #16
	scvtf d1, x2, #64
	ucvtf s1, x2, #3
	ucvtf d1, w2, #32
	frintp s0, s1
	frintm d0, d1
	frinta s2, s3
	frintx d2, d3
	frinti s2, s3
	frintn d2, d3
	frintz s2, s3
	fcvtps x0, s1
	fcvtms x0, d1
	fcvtas x0, s1
	fcvtpu x0, d1
