"""Build Han browsing indexes from the Unicode 17 Unihan distribution."""
import unicodedata
import zipfile


def bopomofo_initial(pinyin):
    # Preserve the diaeresis when stripping the four tone marks.
    s = ''.join(c for c in unicodedata.normalize('NFD', pinyin.lower())
                if c not in '\u0300\u0301\u0304\u030c')
    s = unicodedata.normalize('NFC', s)
    initials = dict(zip('b p m f d t n l g k h j q x zh ch sh r z c s'.split(),
                        'ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙ'))
    for onset in ('zh','ch','sh',s[:1]):
        if onset in initials and s.startswith(onset):
            return initials[onset]
    for onset, initial in [('yu','ㄩ'),('y','ㄧ'),('w','ㄨ'),('ang','ㄤ'),('eng','ㄥ'),
                           ('er','ㄦ'),('an','ㄢ'),('en','ㄣ'),('ai','ㄞ'),('ei','ㄟ'),
                           ('ao','ㄠ'),('ou','ㄡ'),('a','ㄚ'),('o','ㄛ'),('e','ㄜ'),
                           ('i','ㄧ'),('u','ㄨ'),('ü','ㄩ')]:
        if s.startswith(onset):
            return initial
    return ''


def indexes(path):
    tables = [{} for _ in range(5)]
    with zipfile.ZipFile(path) as z:
        for file in ['Unihan_IRGSources.txt', 'Unihan_Readings.txt']:
            with z.open(file) as records:
                for record in records:
                    if not record.startswith(b'U+'):
                        continue
                    point, field, data = record.decode('utf-8').rstrip().split('\t')
                    if field not in {'kRSUnicode','kMandarin','kJapanese','kHangul'}:
                        continue
                    cp = int(point[2:], 16)
                    values = data.split()
                    def insert(index, groups):
                        labels = sorted(set(filter(None, groups)))
                        if labels:
                            tables[index][cp,cp] = '|'.join(labels)
                    if field == 'kRSUnicode':
                        radicals = [int(v.split('.')[0].rstrip("'")) for v in values]
                        insert(0, (f'{r:03} {chr(0x2eff+r)}' for r in radicals if 1<=r<=214))
                    elif field == 'kMandarin':
                        insert(1,(bopomofo_initial(v) for v in values))
                        insert(2,(unicodedata.normalize('NFD',v)[0].upper() for v in values))
                    elif field == 'kHangul':
                        insert(3,(v.split(':')[0] for v in values))
                    else:
                        def hiragana(s):
                            c=ord(s[0])
                            if 0x30a1<=c<=0x30f6:
                                c-=0x60
                            return chr(c) if 0x3041<=c<=0x3096 else ''
                        insert(4,(hiragana(v) for v in values))
    return tables
