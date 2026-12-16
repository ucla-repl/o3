SELECT count(*) FROM r1
JOIN r5 ON r1.a72 = r5.a82
JOIN r8 ON r1.a72 = r8.a369
JOIN r9 ON r1.a72 = r9.a50
JOIN r7 ON r5.a82 = r7.a105
JOIN r3 ON r9.a50 = r3.a46
JOIN r4 ON r7.a105 = r4.a16
JOIN r6 ON r4.a16 = r6.a47
JOIN r2 ON r6.a47 = r2.a71
JOIN r0 ON r2.a71 = r0.a333;
