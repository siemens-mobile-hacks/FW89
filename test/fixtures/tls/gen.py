#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Test certificates for the browser's HTTPS (doc/browser.md): made for the tests, never used
for anything real, and every one of them says "FW89 test" in its name. The keys are in the
repository or made at test time on purpose: the client must refuse some of these certificates
for what they are, not for where their keys were.

  gen.py OUTDIR     the host tests' set (test/host/browser/test_fetch.c), at test time: two
                    test CAs and server certificates for localhost and 127.0.0.1 with every
                    property the client tells apart (a trusted issuer, RSA-PSS and EC P-384
                    signatures, expired, not yet valid, another host, an unknown issuer, self-
                    signed, and one with all of those faults it can have at once);
                    OUTDIR/manifest.json lists them. Needs the openssl command.
  gen.py --phone   writes the phone's set, test/fixtures/tls/phone (committed): the CA and the
                    server certificate of the debug image's test server (fw89 httpd start --tls)
  gen.py --embedded
                   rewrites services/init/src/httpd_tls.h: that set as DER arrays
  gen.py --check   httpd_tls.h is what the phone's set gives

Everything is made with the openssl command, so that the certificates come from somewhere else
than the library under test.
"""

import argparse
import base64
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PHONE = Path(__file__).resolve().parent / 'phone'
HEADER = ROOT / 'services/init/src/httpd_tls.h'
DAYS = 3650
BOTH = 'subjectAltName=DNS:localhost,IP:127.0.0.1\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature\nextendedKeyUsage=serverAuth\n'


def run(*args, **kw):
    return subprocess.run(['openssl', *args], check=True, capture_output=True, **kw).stdout


def ca(out, name, key, bits_or_curve, pem):
    """A self-signed CA: an RSA key (bits) or an EC one (prime256v1, secp384r1...)."""
    if bits_or_curve.isdigit():
        run('req', '-x509', '-newkey', f'rsa:{bits_or_curve}', '-keyout', str(out / key), '-out',
            str(out / pem), '-nodes', '-sha256', '-days', str(DAYS * 3), '-subj', f'/CN={name}',
            '-addext', 'basicConstraints=critical,CA:TRUE', '-addext', 'keyUsage=critical,keyCertSign,cRLSign')
    else:
        run('ecparam', '-genkey', '-name', bits_or_curve, '-noout', '-out', str(out / key))
        run('req', '-x509', '-key', str(out / key), '-out', str(out / pem), '-sha384', '-days',
            str(DAYS * 3), '-subj', f'/CN={name}', '-addext', 'basicConstraints=critical,CA:TRUE',
            '-addext', 'keyUsage=critical,keyCertSign,cRLSign')


def leaf(out, name, stem, ca_pem, ca_key, key_type, ext=BOTH, sig=('-sha256',), before=None,
         after=None, self_signed=False):
    """A server certificate signed by a CA (or by its own key). key_type: rsa:2048, prime256v1,
    secp384r1. ext: the extension file's text. sig: openssl x509 -req's signature options
    (('-sigopt', 'rsa_padding_mode:pss') for RSA-PSS)."""
    csr = out / f'{stem}.csr'
    extf = out / f'{stem}.ext'
    extf.write_text(ext)
    if key_type.startswith('rsa:'):
        run('req', '-newkey', key_type, '-keyout', str(out / f'{stem}.key'), '-nodes', '-subj',
            f'/CN={name}', '-out', str(csr))
    else:
        run('ecparam', '-genkey', '-name', key_type, '-noout', '-out', str(out / f'{stem}.key'))
        run('req', '-new', '-key', str(out / f'{stem}.key'), '-subj', f'/CN={name}', '-out', str(csr))
    cmd = ['x509', '-req', '-in', str(csr), '-out', str(out / f'{stem}.pem'), '-days', str(DAYS),
           '-extfile', str(extf), *sig]
    if self_signed:
        cmd += ['-signkey', str(out / f'{stem}.key')]
    else:
        cmd += ['-CA', str(out / ca_pem), '-CAkey', str(out / ca_key), '-CAcreateserial']
    if before:
        cmd += ['-not_before', before]
    if after:
        cmd += ['-not_after', after]
    run(*cmd)
    csr.unlink()
    extf.unlink()


def host_set(out):
    out.mkdir(parents=True, exist_ok=True)
    ca(out, 'FW89 Test CA 1', 'ca1.key', '2048', 'ca1.pem')
    ca(out, 'FW89 Test CA 2', 'ca2.key', '2048', 'ca2.pem')
    ca(out, 'FW89 Test EC CA', 'ca-ec.key', 'secp384r1', 'ca-ec.pem')
    leaf(out, 'FW89 test server', 'server', 'ca1.pem', 'ca1.key', 'prime256v1')
    leaf(out, 'FW89 test server RSA', 'server-rsa', 'ca1.pem', 'ca1.key', 'rsa:2048',
         sig=('-sigopt', 'rsa_padding_mode:pss', '-sha256'))
    leaf(out, 'FW89 test server EC chain', 'server-ec', 'ca-ec.pem', 'ca-ec.key', 'prime256v1',
         sig=('-sha384',))
    leaf(out, 'FW89 test server expired', 'expired', 'ca1.pem', 'ca1.key', 'prime256v1',
         before='20200101000000Z', after='20210101000000Z')
    leaf(out, 'FW89 test server future', 'future', 'ca1.pem', 'ca1.key', 'prime256v1',
         before='20950101000000Z', after='20960101000000Z')
    leaf(out, 'FW89 test server other host', 'otherhost', 'ca1.pem', 'ca1.key', 'prime256v1',
         ext=BOTH.replace(',IP:127.0.0.1', ''))
    leaf(out, 'FW89 test server CA 2', 'ca2-server', 'ca2.pem', 'ca2.key', 'prime256v1')
    leaf(out, 'FW89 test server self-signed', 'selfsigned', None, None, 'prime256v1',
         self_signed=True)
    leaf(out, 'FW89 test server everything wrong', 'worst', None, None, 'rsa:1024',
         ext=BOTH.replace(',IP:127.0.0.1', ''), sig=('-sha1',), before='20200101000000Z',
         after='20210101000000Z', self_signed=True)
    for stray in out.glob('*.srl'):
        stray.unlink()
    for name in ('ca1', 'ca2', 'ca-ec'):
        (out / f'{name}.der').write_bytes(der(out / f'{name}.pem'))
    (out / 'manifest.json').write_text(json.dumps({
        'ca': {'pem': 'ca1.pem', 'key': 'ca1.key'},
        'ca2': {'pem': 'ca2.pem', 'key': 'ca2.key'},
        'ca_ec': {'pem': 'ca-ec.pem', 'key': 'ca-ec.key'},
        'servers': {
            'server': {'trusted': True, 'sans': ['localhost', '127.0.0.1'], 'chain': 'RSA CA, ECDSA key'},
            'server-rsa': {'trusted': True, 'sans': ['localhost', '127.0.0.1'], 'chain': 'RSA CA, RSA-PSS signature, RSA key'},
            'server-ec': {'trusted': True, 'sans': ['localhost', '127.0.0.1'], 'chain': 'EC P-384 CA, ECDSA-SHA384'},
            'expired': {'trusted': True, 'error': 'expired'},
            'future': {'trusted': True, 'error': 'not yet valid'},
            'otherhost': {'trusted': True, 'sans': ['localhost'], 'error': 'hostname (on 127.0.0.1)'},
            'ca2-server': {'trusted': False, 'error': 'unknown CA'},
            'selfsigned': {'trusted': False, 'error': 'unknown CA (self-signed)'},
            'worst': {'trusted': False, 'sans': ['localhost'],
                      'error': 'self-signed, expired, hostname, SHA-1, RSA-1024 (needs --weak)'},
        },
    }, indent=1) + '\n')


def phone_set():
    """The debug image's test server: one CA (RSA) and an EC server certificate for localhost
    and 127.0.0.1, valid from 2026 to 2096 (the phone's clock is set within that for the tests)."""
    out = PHONE
    out.mkdir(parents=True, exist_ok=True)
    ca(out, 'FW89 Test CA', 'ca.key', '2048', 'ca.pem')
    leaf(out, 'FW89 test server', 'server', 'ca.pem', 'ca.key', 'prime256v1',
         before='20260101000000Z', after='20960101000000Z')
    for stray in out.glob('*.srl'):
        stray.unlink()


def der(pem):
    text = Path(pem).read_text()
    blocks = re.findall(r'-----BEGIN [A-Z ]+-----\n(.*?)-----END [A-Z ]+-----\n', text, re.S)
    if not blocks:
        raise SystemExit(f'gen.py: {pem}: no PEM block')
    return base64.b64decode(''.join(blocks[0].split()))


def c_array(name, data):
    lines = [f'/* {name}: {len(data)} bytes */', f'const uint8_t {name}[] = {{']
    for i in range(0, len(data), 16):
        lines.append('\t' + ' '.join(f'0x{b:02x},' for b in data[i:i + 16]))
    return '\n'.join(lines) + '\n};\n'


def header_text():
    ca_der, crt_der, key_der = der(PHONE / 'ca.pem'), der(PHONE / 'server.pem'), der(PHONE / 'server.key')
    return f"""/* SPDX-License-Identifier: MIT */
/*
 * The debug image's test TLS server's certificate (httpd.c, "fw89 httpd start --tls"): the
 * DER of test/fixtures/tls/phone/{{ca,server,server}}.pem, written by
 * test/fixtures/tls/gen.py --embedded (--check compares): a test CA ("FW89 Test CA") and its
 * server certificate for localhost and 127.0.0.1, with the private key. Test material, in the
 * repository on purpose (doc/browser.md); it is never used for anything but the phone's own
 * test server, and the CA is trusted by the browser only in debug images.
 */
#pragma once

#include <stdint.h>

#define HTTPD_TLS_CA_LEN      {len(ca_der)}
#define HTTPD_TLS_CERT_LEN    {len(crt_der)}
#define HTTPD_TLS_KEY_LEN     {len(key_der)}

{c_array('httpd_tls_ca', ca_der)}
{c_array('httpd_tls_cert', crt_der)}
{c_array('httpd_tls_key', key_der)}"""


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('outdir', nargs='?', type=Path)
    p.add_argument('--phone', action='store_true')
    p.add_argument('--embedded', action='store_true')
    p.add_argument('--check', action='store_true')
    a = p.parse_args()
    if a.outdir:
        host_set(a.outdir)
    if a.phone:
        phone_set()
    if a.embedded or a.check:
        text = header_text()
        if a.check:
            if HEADER.read_text() != text:
                raise SystemExit(f'gen.py: {HEADER.relative_to(ROOT)} is not what the phone set '
                                 'gives: run test/fixtures/tls/gen.py --embedded')
        else:
            HEADER.write_text(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
