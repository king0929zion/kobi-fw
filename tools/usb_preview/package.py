"""Build a reproducible USB preview zip from the verified C5 Actions artifact."""
from pathlib import Path
import argparse
from hashlib import sha256
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo
from upgrade import TABLE_SHA, check_image, require

ROOT = Path(__file__).resolve().parent
RESOURCE_SHA = '8a8cd8a270a230dd6629adbe44392c793ca7e8f4e4d5925f8e8e2802c2cf1797'

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('digest')
    args = parser.parse_args()
    data = (args.source/'kobi_os_fw.bin').read_bytes()
    check_image(data, args.digest)
    for name, expected in [('partition_table/partition-table.bin', TABLE_SHA), ('kobi-res.bin', RESOURCE_SHA)]:
        require(sha256((args.source/name).read_bytes()).hexdigest() == expected, '分区或资源与基线不符。')
    with ZipFile(args.output, 'x') as out:
        for name, blob in [('kobi_os_fw.bin', data), ('app.sha256', (args.digest+'  kobi_os_fw.bin\n').encode()),
                           ('README.md', (ROOT/'README.md').read_bytes()), ('upgrade.py', (ROOT/'upgrade.py').read_bytes())]:
            info = ZipInfo(name, (2026, 12, 22, 0, 0, 0))
            info.compress_type = ZIP_DEFLATED
            out.writestr(info, blob)

if __name__ == '__main__':
    main()
