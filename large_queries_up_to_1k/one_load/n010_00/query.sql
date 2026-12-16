SELECT count(*) FROM r5
JOIN r0 ON r5.a50 = r0.a51
JOIN r4 ON r5.a50 = r4.a20
JOIN r8 ON r5.a50 = r8.a951
JOIN r9 ON r4.a20 = r9.a44
JOIN r2 ON r4.a20 = r2.a18
JOIN r7 ON r8.a951 = r7.a350
JOIN r6 ON r9.a44 = r6.a93
JOIN r1 ON r6.a93 = r1.a192
JOIN r3 ON r6.a93 = r3.a22;
