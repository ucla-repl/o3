SELECT count(*) FROM r1
JOIN r5 ON r1.a96 = r5.a388
JOIN r4 ON r1.a96 = r4.a42
JOIN r7 ON r1.a96 = r7.a783
JOIN r0 ON r5.a388 = r0.a21
JOIN r8 ON r4.a42 = r8.a190
JOIN r3 ON r7.a783 = r3.a216
JOIN r6 ON r0.a576 = r6.a35
JOIN r9 ON r8.a190 = r9.a3
JOIN r2 ON r9.a3 = r2.a809;
