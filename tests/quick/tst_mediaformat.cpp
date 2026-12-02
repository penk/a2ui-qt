// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <quick/contract/mediaformat.h>
#include <QTest>
#include <QtEndian>

using namespace a2ui::quick::contract;
namespace {
QByteArray box(const char *type, QByteArray body)
{
    QByteArray result(8, '\0');
    qToBigEndian(quint32(body.size() + 8), result.data());
    result.replace(4, 4, type, 4);
    return result + body;
}
QByteArray wave()
{
    return QByteArray::fromHex("524946462600000057415645666d74201000000001000100401f0000803e00000200100064617461020000000000");
}
QByteArray movie(QByteArray reference = QByteArray::fromHex("00000001"))
{
    const auto dref = box("dref", QByteArray::fromHex("0000000000000001") + box("url ", reference));
    return box("ftyp", QByteArray("isom\0\0\0\0isom",12))
        + box("moov", box("trak",box("mdia",box("minf",box("dinf",dref))))) + box("mdat", "data");
}
QByteArray ebml(QByteArray id, QByteArray body)
{
    QByteArray size;
    if (body.size()<127) size.append(char(0x80 | body.size()));
    else { size.append(char(0x40 | (body.size()>>8))); size.append(char(body.size())); }
    return QByteArray::fromHex(id)+size+body;
}
QByteArray webm(QByteArray extra = {}, QByteArray top = {})
{
    return ebml("1a45dfa3",ebml("4282","webm"))+ebml("18538067",
        top+ebml("1549a966",extra)+ebml("1654ae6b",ebml("ae",ebml("86","V_VP8")))+ebml("1f43b675",ebml("a3","frame")));
}
QByteArray oggPage(QByteArray body, QByteArray laces, int flags, quint32 sequence)
{
    QByteArray page(27,'\0'); page.replace(0,4,"OggS"); page[5]=char(flags); page[26]=char(laces.size());
    qToLittleEndian(quint32(7),page.data()+14); qToLittleEndian(sequence,page.data()+18);
    page+=laces+body;
    quint32 crc=0;
    for (auto byte:page) {
        crc^=quint32(uchar(byte))<<24;
        for (int bit=0;bit<8;++bit) crc=(crc<<1)^((crc&0x80000000U) ? 0x04c11db7U : 0U);
    }
    qToLittleEndian(crc,page.data()+22);
    return page;
}
QByteArray ogg(QByteArray tags = QByteArray("OpusTags")+QByteArray(8,'\0'))
{
    const auto head=QByteArray("OpusHead")+QByteArray::fromHex("0101000080bb0000000000");
    return oggPage(head,QByteArray(1,char(head.size())),2,0)
        +oggPage(tags,QByteArray(1,char(tags.size())),0,1)
        +oggPage(QByteArray::fromHex("f8fffe"),QByteArray(1,char(3)),4,2);
}
QByteArray mp3()
{
    return (QByteArray::fromHex("fffb9000")+QByteArray(413,'\0')).repeated(2);
}
QByteArray flac()
{
    return QByteArray("fLaC")+QByteArray::fromHex("80000022")+QByteArray(34,'\0')+QByteArray::fromHex("fff800000000");
}
}
class MediaFormatTest : public QObject {
    Q_OBJECT
private slots:
    void containers()
    {
        QCOMPARE(mediaFormat(webm()),QByteArray("webm"));
        QCOMPARE(mediaFormat(ogg()),QByteArray("ogg"));
        QCOMPARE(mediaFormat(mp3()),QByteArray("mp3"));
        QCOMPARE(mediaFormat(flac()),QByteArray("flac"));
        QCOMPARE(mediaFormat(QByteArray::fromHex("49443304000000000000")+mp3()),QByteArray("mp3"));
        for (auto id : {"3cb923","3eb923","4444","1941a469","1043a770","6e67"})
            QVERIFY(mediaFormat(webm(ebml(id,"external"))).isEmpty());
        QVERIFY(mediaFormat(webm(ebml("3c83ab","other.mkv"))).isEmpty());
        QVERIFY(mediaFormat(webm(ebml("3e83bb","other.mkv"))).isEmpty());
        auto large=movie(); large.replace(0,4,QByteArray::fromHex("ffffffff")); QVERIFY(mediaFormat(large).isEmpty());
        auto extended=movie(); extended.replace(0,4,QByteArray::fromHex("00000001")); QVERIFY(mediaFormat(extended).isEmpty());
        QVERIFY(mediaFormat(movie()+box("moov",box("rmra",box("rdrf","location")))).isEmpty());
        QVERIFY(mediaFormat(movie()+box("moov",box("dref",QByteArray::fromHex("00000000ffffffff")))).isEmpty());
        const auto sample=box("avc1",QByteArray::fromHex("0000000000000002"));
        QVERIFY(mediaFormat(movie()+box("moov",box("stsd",QByteArray::fromHex("0000000000000001")+sample))).isEmpty());
        QVERIFY(mediaFormat(QByteArray::fromHex("49443304000000000000")+wave()).isEmpty());
    }
    void sampleReferences()
    {
        auto sample=[](QByteArray extra) {
            QByteArray fields(28,'\0'); fields[7]=1;
            return box("mp4a",fields+extra);
        };
        auto withSample=[&](QByteArray extra) {
            return movie()+box("moov",box("trak",box("mdia",box("minf",box("stbl",
                box("stsd",QByteArray::fromHex("0000000000000001")+sample(extra)))))));
        };
        QVERIFY(mediaFormat(withSample(box("url ",QByteArray::fromHex("00000000")+"https://invalid/a"))).isEmpty());
        QVERIFY(mediaFormat(withSample(box("wave",box("rmra",box("rdrf","location"))))).isEmpty());
        const auto self=QByteArray::fromHex("00000000031900010004114015000000000000000000000005021210060102");
        QCOMPARE(mediaFormat(withSample(box("esds",self))),QByteArray("mp4"));
        const auto external=QByteArray::fromHex("0000000003100001200c")+"https://host";
        QVERIFY(mediaFormat(withSample(box("esds",external))).isEmpty());
        QVERIFY(mediaFormat(withSample(box("esds",QByteArray::fromHex("00000000038080808000")))).isEmpty());
    }
    void id3References()
    {
        auto tag=[](const char *id,QByteArray payload) {
            QByteArray frame(id,4); frame+=QByteArray(6,'\0'); frame[7]=char(payload.size()); frame+=payload;
            QByteArray header=QByteArray::fromHex("49443304000000000000"); header[9]=char(frame.size());
            return header+frame+mp3();
        };
        QCOMPARE(mediaFormat(tag("TIT2",QByteArray("\0Title",6))),QByteArray("mp3"));
        QVERIFY(mediaFormat(tag("APIC",QByteArray("\0-->\0\x03\0https://invalid/a",25))).isEmpty());
        QVERIFY(mediaFormat(tag("LINK","external-resource")).isEmpty());
        QVERIFY(mediaFormat(tag("WXXX","https://invalid/a")).isEmpty());
        QVERIFY(mediaFormat(tag("PRIV","#EXTM3U\nhttps://invalid/a")).isEmpty());
    }
    void matroskaOffsets()
    {
        auto seek=[](QByteArray id,char offset) { return ebml("114d9b74",ebml("4dbb",ebml("53ab",id)+ebml("53ac",QByteArray(1,offset)))); };
        auto info=seek(QByteArray::fromHex("1549a966"),0);
        QCOMPARE(mediaFormat(webm({},seek(QByteArray::fromHex("1549a966"),char(info.size())))),QByteArray("webm"));
        QVERIFY(mediaFormat(webm({},info)).isEmpty());
        QVERIFY(mediaFormat(webm({},seek(QByteArray::fromHex("1941a469"),0))).isEmpty());
        const auto cues=ebml("1c53bb6b",ebml("bb",ebml("b7",ebml("f7",QByteArray(1,1))+ebml("f1",QByteArray(1,0))+ebml("f0",QByteArray(1,1)))));
        QVERIFY(mediaFormat(webm({},cues)).isEmpty());
    }
    void artworkComments()
    {
        QByteArray comment; auto word=[&](quint32 value) { char bytes[4]; qToLittleEndian(value,bytes); comment.append(bytes,4); };
        word(0); word(1); const QByteArray entry="METADATA_BLOCK_PICTURE=external"; word(quint32(entry.size())); comment+=entry;
        QByteArray block(4,'\0'); qToBigEndian(quint32(comment.size()),block.data()); block[0]=char(0x84);
        const auto bytes=QByteArray("fLaC")+QByteArray::fromHex("00000022")+QByteArray(34,'\0')+block+comment+QByteArray::fromHex("fff800000000");
        QVERIFY(mediaFormat(bytes).isEmpty());
        QVERIFY(mediaFormat(ogg(QByteArray("OpusTags")+comment)).isEmpty());
        auto corrupt=ogg(); corrupt[22]^=1; QVERIFY(mediaFormat(corrupt).isEmpty());
        const QByteArray key="COVERART="+QByteArray(600,'x');
        QByteArray split=QByteArray("OpusTags")+QByteArray(8,'\0');
        qToLittleEndian(quint32(1),split.data()+12);
        char length[4]; qToLittleEndian(quint32(key.size()),length); split.append(length,4); split+=key;
        const auto head=QByteArray("OpusHead")+QByteArray::fromHex("0101000080bb0000000000");
        const auto linked=oggPage(head,QByteArray(1,char(head.size())),2,0)
            +oggPage(split.first(255),QByteArray(1,char(255)),0,1)
            +oggPage(split.sliced(255),QByteArray(1,char(255))+QByteArray(1,char(split.size()-510)),1,2)
            +oggPage(QByteArray::fromHex("f8fffe"),QByteArray(1,char(3)),4,3);
        QVERIFY(mediaFormat(linked).isEmpty());
    }
    void corpus()
    {
        QCOMPARE(mediaFormat(wave()), QByteArray("wav"));
        QCOMPARE(mediaFormat(movie()), QByteArray("mp4"));
        QVERIFY(mediaFormat(movie(QByteArray::fromHex("00000000") + "https://invalid/a\0")).isEmpty());
        QVERIFY(mediaFormat(movie(QByteArray::fromHex("00000001") + "location")).isEmpty());
        QVERIFY(mediaFormat(movie() + box("rmra", box("rdrf", "https://invalid"))).isEmpty());
        const QList<QByteArray> refused = {"#EXTM3U\nhttps://invalid/a", "<MPD/>", "v=0\n", "ffconcat version 1.0\n",
            "[playlist]\nFile1=https://invalid/a", "<asx/>", "<playlist/>", "https://invalid/a", "", "OggS", "fLaC",
            QByteArray::fromHex("1a45dfa3"), QByteArray::fromHex("fffbb000"), "RIFF0000WAVE"};
        for (const auto &bytes : refused) {
            QVERIFY2(mediaFormat(bytes).isEmpty(), bytes.constData());
            QVERIFY(mediaFormat(QByteArray::fromHex("49443304000000000000") + bytes).isEmpty());
            QVERIFY(mediaFormat("prefix" + bytes).isEmpty());
        }
        auto corrupt = wave(); corrupt[4] = char(0xff); QVERIFY(mediaFormat(corrupt).isEmpty());
        QVERIFY(mediaFormat(wave() + "#EXTM3U").isEmpty());
    }
    void mutation()
    {
        const QList<QByteArray> seeds = {wave(), movie(), webm(), ogg(), mp3(), flac(), QByteArray::fromHex("4944330400000000000c544954320000000200000041")+mp3(), QByteArray("#EXTM3U\nhttps://invalid/a"),
            QByteArray::fromHex("1a45dfa3801853806700ffffffffffffff")};
        quint32 random = 0x78563412;
        for (const auto &seed : seeds) {
            for (qsizetype length = 0; length < seed.size(); ++length) {
                const auto bytes = seed.first(length);
                QVERIFY(mediaFormat(bytes).isEmpty());
            }
            for (int i = 0; i < 4096; ++i) {
                auto bytes = seed;
                random = random * 1664525U + 1013904223U;
                if (!bytes.isEmpty()) bytes[qsizetype(random % quint32(bytes.size()))] = char(random >> 24);
                const auto format = mediaFormat(bytes);
                QVERIFY(format.isEmpty() || format == "wav" || format == "mp4" || format == "webm"
                    || format == "ogg" || format == "mp3" || format == "flac");
            }
        }
    }
};
QTEST_GUILESS_MAIN(MediaFormatTest)
#include "tst_mediaformat.moc"
