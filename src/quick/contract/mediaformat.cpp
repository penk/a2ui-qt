// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "mediaformat.h"
#include <QtEndian>
#include <QSet>
#include <QVector>
#include <QHash>
#include <array>

namespace a2ui::quick::contract {
namespace {
quint32 be(QByteArrayView b, qsizetype p) { return qFromBigEndian<quint32>(b.data() + p); }
quint32 le(QByteArrayView b, qsizetype p) { return qFromLittleEndian<quint32>(b.data() + p); }
bool descriptors(QByteArrayView b)
{
    if (b.size() < 4 || be(b, 0) != 0) return false;
    struct Range { qsizetype begin, end; int parent; };
    QVector<Range> pending{{4, b.size(), 0}};
    bool es = false, config = false, specific = false, sl = false;
    int work = 0;
    while (!pending.isEmpty()) {
        const auto range = pending.takeLast();
        for (auto p = range.begin; p < range.end;) {
            if (++work > 10000) return false;
            const auto tag = uchar(b[p++]);
            quint32 length = 0;
            bool terminated = false;
            for (int i = 0; i < 4 && p < range.end; ++i) {
                const auto byte = uchar(b[p++]);
                length = (length << 7) | (byte & 127);
                if (!(byte & 128)) { terminated = true; break; }
            }
            if (!terminated || length > quint64(range.end - p)) return false;
            const auto end = p + length;
            if (tag == 3 && range.parent == 0 && !es) {
                // Optional ES fields can name another stream or an external URL.
                if (length < 3 || (uchar(b[p + 2]) & 0xe0)) return false;
                es = true;
                pending.append({p + 3, end, 3});
            } else if (tag == 4 && range.parent == 3 && !config) {
                if (length < 13) return false;
                const auto codec = uchar(b[p]);
                if (codec != 0x40 && codec != 0x66 && codec != 0x67 && codec != 0x68
                    && codec != 0x69 && codec != 0x6b) return false;
                if ((uchar(b[p + 1]) >> 2) != 5) return false;
                config = true;
                pending.append({p + 13, end, 4});
            } else if (tag == 5 && range.parent == 4 && !specific) {
                specific = true;
            } else if (tag == 6 && range.parent == 3 && !sl) {
                if (length != 1 || uchar(b[p]) != 2) return false;
                sl = true;
            } else return false;
            p = end;
        }
    }
    return es && config && sl;
}
bool iso(QByteArrayView b)
{
    struct Range { qsizetype begin, end; int depth; };
    QVector<Range> pending{{0, b.size(), 0}};
    bool ftyp = false, moov = false, mdat = false, dref = false;
    int work = 0;
    while (!pending.isEmpty()) {
        const auto range = pending.takeLast();
        if (range.depth > 24) return false;
        for (auto p = range.begin; p < range.end;) {
            if (++work > 100000 || range.end - p < 8) return false;
            quint64 length = be(b,p);
            qsizetype header = 8;
            const auto type = b.sliced(p+4,4);
            if (length == 1) {
                if (range.end - p < 16) return false;
                length = qFromBigEndian<quint64>(b.data()+p+8); header = 16;
            }
            if (length == 0) length = quint64(range.end - p);
            if (length < quint64(header) || length > quint64(range.end-p)) return false;
            const auto end = p + qsizetype(length), start = p + header;
            if (type == "rmra" || type == "rdrf" || type == "rmda" || type == "urn " || type == "uuid") return false;
            if (type == "ftyp") {
                if (p != 0 || ftyp || end-start < 8 || (end-start)%4) return false;
                const auto brand = b.sliced(start,4);
                if (brand != "isom" && brand != "iso2" && brand != "mp41" && brand != "mp42"
                    && brand != "M4A " && brand != "avc1" && brand != "qt  ") return false;
                ftyp = true;
            } else if (type == "moov" || type == "trak" || type == "mdia" || type == "minf"
                || type == "dinf" || type == "stbl" || type == "edts" || type == "mvex"
                || type == "moof" || type == "traf" || type == "udta" || type == "ilst"
                || type == QByteArrayView("\xa9too",4) || type == QByteArrayView("\xa9nam",4)
                || type == QByteArrayView("\xa9" "ART",4) || type == QByteArrayView("\xa9" "alb",4)) {
                if (type == "moov") moov = true;
                pending.append({start,end,range.depth+1});
            } else if (type == "meta") {
                if (end-start < 4 || be(b,start) != 0) return false;
                pending.append({start+4,end,range.depth+1});
            } else if (type == "dref") {
                if (end-start < 8 || be(b,start) != 0 || be(b,start+4) != 1) return false;
                dref = true;
                // Only one empty, self-contained URL entry is permitted.
                if (end-start != 20 || be(b,start+8) != 12 || b.sliced(start+12,4) != "url "
                    || be(b,start+16) != 1) return false;
            } else if (type == "url ") {
                return false;
            } else if (type == "stsd") {
                if (end-start < 8 || be(b,start) != 0) return false;
                auto entry = start+8;
                const auto count = be(b,start+4);
                if (count == 0 || count > 64) return false;
                for (quint32 i=0; i<count; ++i) {
                    if (end-entry < 16) return false;
                    const auto size = be(b,entry);
                    if (size < 16 || size > quint64(end-entry)) return false;
                    const auto codec = b.sliced(entry+4,4);
                    // Exclude sample descriptions with their own resource semantics.
                    if (codec != "avc1" && codec != "avc3" && codec != "hvc1" && codec != "hev1"
                        && codec != "vp09" && codec != "av01" && codec != "mp4a" && codec != "alac"
                        && codec != "Opus" && codec != "fLaC" && codec != "sowt" && codec != "twos") return false;
                    if (qFromBigEndian<quint16>(b.data()+entry+14) != 1) return false;
                    const bool audio = codec == "mp4a" || codec == "alac" || codec == "Opus"
                        || codec == "fLaC" || codec == "sowt" || codec == "twos";
                    qsizetype fields = audio ? 36 : 86;
                    if (audio) {
                        if (size < 36) return false;
                        const auto version = qFromBigEndian<quint16>(b.data() + entry + 16);
                        if (version > 2) return false;
                        if (version == 1) fields = 52;
                        if (version == 2) fields = 72;
                    }
                    if (size < fields) return false;
                    pending.append({entry + fields, entry + size, range.depth + 1});
                    entry += size;
                }
                if (entry != end) return false;
            } else if (type == "esds") {
                if (!descriptors(b.sliced(start, end - start))) return false;
            } else if (type == "mdat") {
                if (end == start) return false;
                mdat = true;
            } else if (type != "mvhd" && type != "tkhd" && type != "mdhd" && type != "hdlr"
                && type != "vmhd" && type != "smhd" && type != "nmhd" && type != "stts"
                && type != "ctts" && type != "stsc" && type != "stsz" && type != "stz2"
                && type != "stco" && type != "co64" && type != "stss" && type != "sdtp"
                && type != "sgpd" && type != "sbgp"
                && type != "elst" && type != "mehd" && type != "trex" && type != "mfhd"
                && type != "tfhd" && type != "tfdt" && type != "trun" && type != "sidx"
                && type != "free" && type != "skip" && type != "wide" && type != "data"
                && type != "avcC" && type != "hvcC" && type != "vpcC" && type != "av1C"
                && type != "dOps" && type != "dfLa" && type != "alac" && type != "chan"
                && type != "btrt" && type != "pasp" && type != "clap" && type != "colr") return false;
            p = end;
        }
    }
    return ftyp && moov && mdat && dref;
}
bool vint(QByteArrayView b, qsizetype &p, quint64 &value, bool id)
{
    if (p >= b.size() || uchar(b[p]) == 0) return false;
    const auto first = uchar(b[p]);
    int size = 1; uchar mask = 0x80;
    while (!(first & mask)) { ++size; mask >>= 1; }
    if (size > (id ? 4 : 8) || size > b.size()-p) return false;
    value = id ? first : first & (mask-1);
    for (int i=1;i<size;++i) value = (value<<8) | uchar(b[p+i]);
    p += size;
    // Unknown lengths prevent proving that the input is complete.
    return id || value != ((quint64(1) << (7*size))-1);
}
bool matroska(QByteArrayView b)
{
    struct Range { qsizetype begin,end; int depth; quint64 parent = 0; };
    QVector<Range> pending{{0,b.size(),0}};
    bool header=false, segment=false, doc=false, tracks=false, cluster=false;
    int work=0;
    qsizetype segmentStart = -1;
    QHash<qsizetype,quint64> elements;
    QHash<qsizetype,QPair<qsizetype,qsizetype>> clusters;
    QSet<qsizetype> blocks;
    QList<QPair<quint64,quint64>> seeks, cues;
    const QSet<quint64> masters = {0x1a45dfa3,0x18538067,0x114d9b74,0x4dbb,0x1549a966,
        0x1654ae6b,0xae,0xe0,0xe1,0x1f43b675,0xa0,0x75a1,0xa6,0x1c53bb6b,0xbb,0xb7,
        0x1254c367,0x7373,0x63c0,0x67c8,0x55b0,0x55d0};
    while (!pending.isEmpty()) {
        auto range=pending.takeLast(); if (range.depth>24) return false;
        for (auto p=range.begin;p<range.end;) {
            const auto elementStart = p;
            quint64 id=0,length=0;
            if (++work>100000 || !vint(b,p,id,true) || !vint(b,p,length,false)
                || p>range.end || length>quint64(range.end-p)) return false;
            const auto end=p+qsizetype(length);
            if (range.parent == 0x18538067) elements.insert(elementStart,id);
            if (range.parent == 0x1f43b675 && (id == 0xa3 || id == 0xa0)) blocks.insert(elementStart);
            if (id == 0x4dbb || id == 0xb7) {
                quint64 target = 0, offset = 0, relative = 0;
                QSet<quint64> fields;
                for (auto field = p; field < end;) {
                    quint64 name = 0, size = 0;
                    if (++work > 100000 || !vint(b,field,name,true) || !vint(b,field,size,false)
                        || field > end || size > quint64(end-field) || size > 8 || fields.contains(name)) return false;
                    fields.insert(name);
                    quint64 value = 0;
                    for (quint64 i = 0; i < size; ++i) value = (value << 8) | uchar(b[field+qsizetype(i)]);
                    field += qsizetype(size);
                    if (id == 0x4dbb) {
                        if (name == 0x53ab && size > 0 && size <= 4) target = value;
                        else if (name == 0x53ac) offset = value;
                        else return false;
                    } else {
                        if (name == 0xf1) offset = value;
                        else if (name == 0xf0) relative = value;
                        else if (name != 0xf7 && name != 0xb2 && name != 0x5378) return false;
                    }
                }
                if (id == 0x4dbb) {
                    if (!fields.contains(0x53ac) || (target != 0x1549a966 && target != 0x1654ae6b
                        && target != 0x1c53bb6b && target != 0x1254c367 && target != 0x1f43b675)) return false;
                    seeks.append({offset,target});
                } else {
                    if (!fields.contains(0xf1) || !fields.contains(0xf7)) return false;
                    cues.append({offset,relative});
                }
            }
            // Linked segments, attachments, chapters and codec state changes are
            // excluded, including references hidden in optional Matroska trees.
            if (id==0x1941a469 || id==0x1043a770 || id==0x3cb923 || id==0x3eb923
                || id==0x3c83ab || id==0x3e83bb || id==0x6924 || id==0x6624
                || id==0x4444 || id==0x6e67 || id==0x6ebc || id==0xa4 || id==0x41e4) return false;
            if (id==0x1a45dfa3) { if (range.depth || header) return false; header=true; }
            if (id==0x18538067) { if (range.depth || segment || !header) return false; segment=true; segmentStart=p; }
            if (id==0x4282) { auto name=b.sliced(p,qsizetype(length)); if(name!="webm" && name!="matroska") return false; doc=true; }
            if (id == 0x1549a966 || id == 0x1654ae6b || id == 0x1c53bb6b || id == 0x1254c367
                || id == 0x114d9b74 || id == 0x1f43b675) {
                if (range.parent != 0x18538067) return false;
            }
            if (id==0x1654ae6b) tracks=true;
            if (id==0x1f43b675) { cluster=true; clusters.insert(elementStart,{p,end}); }
            if (id==0x86) {
                const auto codec=b.sliced(p,qsizetype(length));
                if (codec!="V_VP8" && codec!="V_VP9" && codec!="V_AV1" && codec!="V_MPEG4/ISO/AVC"
                    && codec!="A_OPUS" && codec!="A_VORBIS" && codec!="A_AAC" && codec!="A_FLAC"
                    && codec!="A_PCM/INT/LIT") return false;
            }
            if (masters.contains(id) && id != 0x4dbb && id != 0xb7) pending.append({p,end,range.depth+1,id});
            p=end;
        }
    }
    if (!header || !segment || !doc || !tracks || !cluster || segmentStart < 0) return false;
    // Index hints must name elements already checked in the physical tree.
    for (const auto &seek : seeks) {
        if (seek.first > quint64(b.size()-segmentStart)
            || elements.value(segmentStart+qsizetype(seek.first)) != seek.second) return false;
    }
    for (const auto &cue : cues) {
        if (cue.first > quint64(b.size()-segmentStart)) return false;
        const auto position = segmentStart+qsizetype(cue.first);
        if (elements.value(position) != 0x1f43b675) return false;
        const auto bounds = clusters.value(position);
        if (cue.second > quint64(bounds.second-bounds.first)
            || (cue.second && !blocks.contains(bounds.first+qsizetype(cue.second)))) return false;
    }
    return true;
}
bool wave(QByteArrayView b)
{
    if (b.size()<44 || le(b,4)!=quint64(b.size()-8) || b.sliced(8,4)!="WAVE") return false;
    bool fmt=false, data=false;
    for (qsizetype p=12;p<b.size();) {
        if (b.size()-p<8) return false;
        const auto type=b.sliced(p,4); const auto length=le(b,p+4); p+=8;
        if (length>quint64(b.size()-p)) return false;
        if (type=="fmt ") {
            if(fmt || length<16) return false;
            const auto code=qFromLittleEndian<quint16>(b.data()+p);
            if (code!=1 && code!=3 && code!=0xfffe) return false;
            fmt=true;
        } else if (type=="data") { if(!fmt || !length || data) return false; data=true; }
        else if (type!="JUNK" && type!="PAD " && type!="fact") return false;
        p+=length;
        if (length%2) { if(p==b.size()) return false; ++p; }
    }
    return fmt && data;
}
bool comments(QByteArrayView b, bool framing = false)
{
    if (b.size() > 1024 * 1024 || b.size() < 8) return false;
    qsizetype p = 4;
    const auto vendor = le(b, 0);
    if (vendor > quint64(b.size() - p)) return false;
    p += vendor;
    if (b.size() - p < 4) return false;
    const auto count = le(b, p);
    p += 4;
    if (count > 10000) return false;
    for (quint32 i = 0; i < count; ++i) {
        if (b.size() - p < 4) return false;
        const auto size = le(b, p);
        p += 4;
        if (size > quint64(b.size() - p)) return false;
        const auto entry = b.sliced(p, size);
        const auto equal = entry.indexOf('=');
        if (equal < 1 || equal > 64) return false;
        const auto key = entry.first(equal).toByteArray().toUpper();
        // Artwork metadata can invoke another decoder. Keep only inert text.
        if (key != "ENCODER" && key != "TITLE" && key != "ARTIST" && key != "ALBUM"
            && key != "ALBUMARTIST" && key != "DATE" && key != "TRACKNUMBER"
            && key != "TRACKTOTAL" && key != "DISCNUMBER" && key != "DISCTOTAL"
            && key != "GENRE" && key != "COPYRIGHT" && key != "COMMENT"
            && key != "DESCRIPTION" && key != "PERFORMER" && key != "LICENSE"
            && key != "ORGANIZATION" && key != "CONTACT" && key != "LOCATION") return false;
        p += size;
    }
    return framing ? p + 1 == b.size() && b[p] == 1 : p == b.size();
}
quint32 oggCrc(QByteArrayView page)
{
    static constexpr auto table = [] {
        std::array<quint32, 256> values{};
        for (quint32 i = 0; i < values.size(); ++i) {
            quint32 value = i << 24;
            for (int bit = 0; bit < 8; ++bit)
                value = (value << 1) ^ ((value & 0x80000000U) ? 0x04c11db7U : 0U);
            values[i] = value;
        }
        return values;
    }();
    quint32 crc = 0;
    for (qsizetype i = 0; i < page.size(); ++i) {
        const auto byte = i >= 22 && i < 26 ? uchar(0) : uchar(page[i]);
        crc = (crc << 8) ^ table[((crc >> 24) ^ byte) & 255];
    }
    return crc;
}
bool ogg(QByteArrayView b)
{
    struct Stream {
        QByteArray packet;
        quint32 sequence = 0;
        int packets = 0, headers = 3, codec = 0;
        bool partial = false, ended = false;
    };
    QHash<quint32, Stream> streams;
    int pages = 0;
    for (qsizetype p = 0; p < b.size();) {
        if (++pages > 100000 || b.size() - p < 27 || b.sliced(p, 4) != "OggS" || b[p + 4] != 0) return false;
        const auto flags = uchar(b[p + 5]), count = uchar(b[p + 26]);
        if ((flags & ~7) || b.size() - p - 27 < count) return false;
        qsizetype size = 0;
        for (int i = 0; i < count; ++i) size += uchar(b[p + 27 + i]);
        auto start = p + 27 + count;
        if (size > b.size() - start || oggCrc(b.sliced(p, 27 + count + size)) != le(b, p + 22)) return false;
        const auto serial = le(b, p + 14);
        if (flags & 2) {
            if (streams.contains(serial) || streams.size() >= 16 || (flags & 1)) return false;
            streams.insert(serial, Stream{});
        } else if (!streams.contains(serial)) return false;
        auto &stream = streams[serial];
        if (stream.ended || stream.partial != bool(flags & 1) || le(b, p + 18) != stream.sequence++) return false;
        for (int i = 0; i < count; ++i) {
            const auto length = uchar(b[p + 27 + i]);
            if (stream.packets < stream.headers) {
                if (stream.packet.size() + length > 1024 * 1024) return false;
                stream.packet.append(b.data() + start, length);
            }
            start += length;
            stream.partial = length == 255;
            if (stream.partial) continue;
            const QByteArrayView packet(stream.packet);
            if (stream.packets == 0) {
                if (packet.size() >= 19 && packet.startsWith("OpusHead")) {
                    stream.codec = 1; stream.headers = 2;
                } else if (packet.size() >= 30 && packet.startsWith(QByteArrayView("\x01vorbis", 7))) stream.codec = 2;
                else if (packet.size() >= 42 && packet.startsWith(QByteArrayView("\x80theora", 7))) stream.codec = 3;
                else return false;
            } else if (stream.packets == 1) {
                const auto prefix = stream.codec == 1 ? QByteArrayView("OpusTags", 8)
                    : stream.codec == 2 ? QByteArrayView("\x03vorbis", 7) : QByteArrayView("\x81theora", 7);
                if (!packet.startsWith(prefix) || !comments(packet.sliced(prefix.size()), stream.codec == 2)) return false;
            } else if (stream.packets == 2 && stream.headers == 3) {
                const auto prefix = stream.codec == 2 ? QByteArrayView("\x05vorbis", 7) : QByteArrayView("\x82theora", 7);
                if (!packet.startsWith(prefix)) return false;
            }
            stream.packet.clear();
            ++stream.packets;
        }
        if (flags & 4) {
            if (stream.partial || stream.packets <= stream.headers) return false;
            stream.ended = true;
        }
        p = start;
    }
    if (streams.isEmpty()) return false;
    for (const auto &stream : streams) if (!stream.ended) return false;
    return true;
}
bool mp3(QByteArrayView b)
{
    qsizetype p=0;
    if (b.startsWith("ID3")) {
        if (b.size() < 10 || (b[3] != 3 && b[3] != 4) || b[4] != 0 || b[5] != 0) return false;
        quint32 length = 0;
        for (int i = 6; i < 10; ++i) {
            if (uchar(b[i]) & 0x80) return false;
            length = (length << 7) | uchar(b[i]);
        }
        const qsizetype end = 10 + length;
        if (end > b.size()) return false;
        p = 10;
        int tags = 0;
        while (p < end) {
            if (++tags > 10000) return false;
            if (b[p] == 0) {
                while (p < end) if (b[p++] != 0) return false;
                break;
            }
            if (end - p < 10 || b[p + 8] != 0 || b[p + 9] != 0) return false;
            const auto tag = b.sliced(p, 4);
            // Linked artwork, URL frames, private payloads and nested chapters
            // are excluded. Only standard text and comment frames are accepted.
            if (tag != "TIT2" && tag != "TPE1" && tag != "TPE2" && tag != "TALB"
                && tag != "TRCK" && tag != "TPOS" && tag != "TYER" && tag != "TDRC"
                && tag != "TCON" && tag != "TSSE" && tag != "TCOP" && tag != "COMM"
                && tag != "USLT" && tag != "TLEN") return false;
            quint32 size = 0;
            for (int i = 4; i < 8; ++i) {
                const auto byte = uchar(b[p + i]);
                if (b[3] == 4 && (byte & 0x80)) return false;
                size = (size << (b[3] == 4 ? 7 : 8)) | byte;
            }
            p += 10;
            if (size > quint64(end - p)) return false;
            p += size;
        }
        p = end;
    }
    int frames=0;
    constexpr int rates[3]={44100,48000,32000};
    constexpr int mpeg1[15]={0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
    constexpr int mpeg2[15]={0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
    while(p<b.size()) {
        if(b.size()-p==128 && b.sliced(p,3)=="TAG") { p+=128; break; }
        if(++frames>100000 || b.size()-p<4) return false;
        const auto h=be(b,p), version=(h>>19)&3, bitrate=(h>>12)&15, rate=(h>>10)&3;
        if((h&0xffe00000)!=0xffe00000 || version==1 || ((h>>17)&3)!=1 || !bitrate || bitrate==15 || rate==3) return false;
        const int frequency=rates[rate]/(version==3 ? 1 : version==2 ? 2 : 4);
        const int size=(version==3 ? 144000*mpeg1[bitrate] : 72000*mpeg2[bitrate])/frequency+int((h>>9)&1);
        if(size<4 || size>b.size()-p) return false;
        p+=size;
    }
    return frames>=2 && p==b.size();
}
bool flac(QByteArrayView b)
{
    qsizetype p=4; bool first=true, last=false;
    int blocks=0;
    while(!last) {
        if(++blocks>10000 || b.size()-p<4) return false;
        const auto type=uchar(b[p])&127;
        last=uchar(b[p])&128;
        auto length=be(b,p)&0xffffff; p+=4;
        if(length>quint64(b.size()-p) || (first && (type!=0 || length!=34))) return false;
        if(!first && type!=1 && type!=3 && type!=4) return false;
        if (type == 4 && !comments(b.sliced(p, length))) return false;
        first=false; p+=length;
    }
    return b.size()-p>=6 && uchar(b[p])==0xff && (uchar(b[p+1])&0xfe)==0xf8;
}
}
QByteArray mediaFormat(QByteArrayView b)
{
    if (b.size()>256*1024*1024 || b.size()<12) return {};
    if (b.sliced(4,4)=="ftyp") return iso(b) ? QByteArray("mp4") : QByteArray{};
    if (b.startsWith(QByteArrayView("\x1a\x45\xdf\xa3",4))) return matroska(b) ? QByteArray("webm") : QByteArray{};
    if (b.startsWith("RIFF")) return wave(b) ? QByteArray("wav") : QByteArray{};
    if (b.startsWith("OggS")) return ogg(b) ? QByteArray("ogg") : QByteArray{};
    if (b.startsWith("fLaC")) return flac(b) ? QByteArray("flac") : QByteArray{};
    if (b.startsWith("ID3") || (uchar(b[0])==255 && (uchar(b[1])&0xe0)==0xe0)) return mp3(b) ? QByteArray("mp3") : QByteArray{};
    return {};
}
}
