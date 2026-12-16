SELECT count(*) FROM r2
JOIN r6 ON r2.a58 = r6.a78
JOIN r9 ON r2.a58 = r9.a91
JOIN r7 ON r2.a91 = r7.a32
JOIN r3 ON r6.a78 = r3.a57
JOIN r8 ON r9.a91 = r8.a45
JOIN r4 ON r7.a32 = r4.a66
JOIN r1 ON r7.a32 = r1.a91
JOIN r0 ON r3.a5 = r0.a325
JOIN r5 ON r8.a45 = r5.a70;
