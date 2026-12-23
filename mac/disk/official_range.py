#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Bounded, seekable official HTTPS object; no archive stored on disk.

Requires HTTP 206 and a stable strong ETag on every read. A fixed reviewed URL
is passed by the caller. Range consistency is not publisher signature validation.
"""
from __future__ import annotations
import io
import http.client
import urllib.error
import re
import time
import urllib.parse
import urllib.request
from recovery_stream import need, GIB

class OfficialRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        parsed = urllib.parse.urlsplit(newurl)
        need(parsed.scheme == 'https' and parsed.hostname == 'dl.google.com'
             and parsed.port in (None, 443) and not parsed.username, 'non-official redirect rejected')
        return super().redirect_request(req, fp, code, msg, headers, newurl)

class OfficialRange(io.RawIOBase):
    BLOCK = 8 << 20

    def __init__(self, url: str, opener=None):
        super().__init__()
        parsed = urllib.parse.urlsplit(url)
        need(parsed.scheme == 'https' and parsed.hostname == 'dl.google.com'
             and parsed.port in (None, 443) and not parsed.username, 'only official HTTPS host allowed')
        self.url, self.opener = url, opener or urllib.request.build_opener(OfficialRedirect())
        self.pos, self.transferred, self.requests = 0, 0, 0
        self.cached_at, self.cached = -1, b''
        self.started = time.monotonic()
        request = urllib.request.Request(url, headers={'Range': 'bytes=0-0', 'Accept-Encoding': 'identity'})
        with self.opener.open(request, timeout=60) as response:
            need(response.status == 206, 'server did not honor HTTP Range')
            match = re.fullmatch(r'bytes 0-0/(\d+)', response.headers.get('Content-Range', ''))
            need(match is not None, 'invalid initial Content-Range')
            self.size = int(match.group(1))
            self.etag = response.headers.get('ETag', '')
            need(self.etag.startswith('"') and self.etag.endswith('"'), 'strong ETag required')
            need(len(response.read(2)) == 1, 'initial range response has wrong length')
        need(0 < self.size <= 10 * GIB, 'remote recovery ZIP size limit')

    def fetch_range(self, request, begin, end):
        for attempt in range(6):
            need(time.monotonic() - self.started <= 1800, 'range read time limit')
            try:
                with self.opener.open(request, timeout=60) as response:
                    need(response.status == 206, 'range request was not honored')
                    need(response.headers.get('ETag') == self.etag, 'remote object changed during extraction')
                    need(response.headers.get('Content-Range') == f'bytes {begin}-{end}/{self.size}',
                         'range response mismatch')
                    need(response.headers.get('Content-Encoding', 'identity') == 'identity', 'encoded range rejected')
                    data = response.read(end - begin + 2)
                    need(len(data) == end - begin + 1, 'range response length mismatch')
                    return data
            except urllib.error.HTTPError as error:
                if error.code not in (408, 429, 500, 502, 503, 504) or attempt == 5:
                    raise
            except (urllib.error.URLError, TimeoutError, ConnectionError, http.client.IncompleteRead):
                if attempt == 5:
                    raise
            print(f'transient range retry {attempt + 1} at byte {begin}', flush=True)
            time.sleep(min(4, 0.5 * (2 ** attempt)))
        raise OSError('Range retry exhausted')

    def readable(self): return True
    def seekable(self): return True
    def tell(self): return self.pos

    def seek(self, offset, whence=0):
        need(whence in (0, 1, 2), 'invalid seek origin')
        target = offset + (0 if whence == 0 else self.pos if whence == 1 else self.size)
        need(0 <= target <= self.size, 'seek outside recovery ZIP')
        self.pos = target
        return target

    def read(self, count=-1):
        need(not self.closed, 'range source closed')
        if count < 0: count = self.size - self.pos
        count = min(count, self.size - self.pos)
        need(count <= 64 << 20, 'single range read exceeds memory limit')
        output = bytearray()
        while count:
            if not self.cached_at <= self.pos < self.cached_at + len(self.cached):
                need(time.monotonic() - self.started <= 1800, 'range read time limit')
                begin = self.pos // self.BLOCK * self.BLOCK
                end = min(begin + self.BLOCK, self.size) - 1
                request = urllib.request.Request(self.url, headers={
                    'Range': f'bytes={begin}-{end}', 'If-Match': self.etag, 'Accept-Encoding': 'identity'})
                data = self.fetch_range(request, begin, end)
                self.cached_at, self.cached = begin, data
                old = self.transferred // GIB
                self.transferred += len(data); self.requests += 1
                if self.transferred // GIB != old:
                    print(f'official range transfer {self.transferred // GIB} GiB', flush=True)
            offset = self.pos - self.cached_at
            take = min(count, len(self.cached) - offset)
            output += self.cached[offset:offset + take]; self.pos += take; count -= take
        return bytes(output)

    def evidence(self):
        return {'source': self.url, 'zip_bytes': self.size, 'strong_etag': self.etag,
                'transferred_bytes': self.transferred, 'range_requests': self.requests,
                'transport': 'HTTPS_OFFICIAL_HOST_IF_MATCH', 'zip_sha256': 'NOT_COMPUTED',
                'independent_publisher_sha256': 'NOT_AVAILABLE'}
