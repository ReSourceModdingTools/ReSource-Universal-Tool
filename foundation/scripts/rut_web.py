"""Requests to web services: answers, downloads and uploads of any size, without holding a file in memory.

Addresses must be https; plain http is for a server on this PC. A login goes only to the address it was given for: a request
that has one does not follow a redirect. A server that asks to wait (429 or 503 with Retry-After) gets what it asks for.
"""

import base64
import email.utils
import errno
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import shutil
import time
import urllib.error
import urllib.parse
import urllib.request

import rut_job_log

SILENT = 60  # seconds without a single byte from the server
WAIT_CODES = 429, 503


def _this_pc(host):
    try:
        return host == 'localhost' or ipaddress.ip_address(host or '').is_loopback
    except ValueError:
        return False


def _checked(url):
    parts = urllib.parse.urlsplit(url)
    if parts.scheme != 'https' and not (parts.scheme == 'http' and _this_pc(parts.hostname)):
        raise ValueError(f'Not a safe web address: {parts.scheme}://{parts.hostname}')
    return url


class _Redirects(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if req.has_header('Authorization'):
            return None
        return super().redirect_request(req, fp, code, msg, headers, _checked(newurl))


class Refused(OSError):
    """The server answered with an error. code: the HTTP status, answer: its text or JSON."""

    def __init__(self, code, answer, host):
        self.code, self.answer = code, answer
        super().__init__(f'{host} answered {code}: {_plain(answer)}')


def _plain(answer):
    """The messages in an error answer, whatever its shape."""
    if isinstance(answer, dict):
        return '. '.join(text if key in ('detail', 'error', 'non_field_errors', '__all__') else f'{key}: {text}' for key, value in answer.items() if (text := _plain(value)))
    if isinstance(answer, list):
        return ', '.join(filter(None, map(_plain, answer)))
    text = str(answer)
    return 'no reason given' if '<html' in text.casefold() or not text.strip() else text.strip()


def _wait(value):
    """Seconds from a Retry-After header, or None."""
    if not value:
        return None
    if value.strip().isdigit():
        return int(value)
    try:
        return max(0, email.utils.parsedate_to_datetime(value).timestamp() - time.time())
    except (TypeError, ValueError):
        return None


class _Part:
    """A piece of a file, as the body of a request."""

    def __init__(self, file, offset, length, progress):
        self.file, self.offset, self.length, self.progress = file, offset, length, progress
        self.rewind()

    def rewind(self):
        self.file.seek(self.offset)
        self.left = self.length

    def read(self, size=-1):
        data = self.file.read(self.left if size is None or size < 0 else min(size, self.left))
        self.left -= len(data)
        if data and self.progress:
            self.progress(self.offset + self.length - self.left)
        return data


class Client:
    def __init__(self, agent, token=None):
        self.agent, self.token = agent, token
        self.opener = urllib.request.build_opener(_Redirects)

    def open(self, url, *, method='GET', body=None, headers=None, login=False):
        head = {'User-Agent': self.agent, **(headers or {})}
        if login:
            if not self.token:
                raise ValueError('No publish token is saved. Add the token of your team first')
            head['Authorization'] = 'Bearer ' + self.token
        host = urllib.parse.urlsplit(url).hostname
        while True:
            if isinstance(body, _Part):
                body.rewind()
            try:
                return self.opener.open(urllib.request.Request(_checked(url), data=body, headers=head, method=method), timeout=SILENT)
            except urllib.error.HTTPError as exc:
                with exc:
                    delay = _wait(exc.headers.get('Retry-After')) if exc.code in WAIT_CODES else None
                    text = exc.read().decode('utf-8', 'replace')
                if delay is None:
                    try:
                        text = json.loads(text)
                    except ValueError:
                        pass
                    raise Refused(exc.code, text, host) from None
                rut_job_log.info(f'{host} asks to wait {delay:.0f} seconds')
                time.sleep(delay)
            except urllib.error.URLError as exc:
                raise OSError(f'{host} could not be reached: {exc.reason}') from None

    def json(self, url, data=None, **more):
        if data is not None:
            more.update(method='POST', body=json.dumps(data).encode('utf-8'), headers={'Content-Type': 'application/json'})
        with self.open(url, **more) as answer:
            text = answer.read()
        return json.loads(text) if text.strip() else None

    def newer(self, url, since=None):
        """(bytes, Last-Modified), or None when nothing changed since that Last-Modified."""
        try:
            with self.open(url, headers={'If-Modified-Since': since} if since else {}) as answer:
                return answer.read(), answer.headers.get('Last-Modified')
        except Refused as exc:
            if exc.code == 304:
                return None
            raise

    def download(self, url, file, progress=None):
        """Write the answer to a new file and give its size. progress(done, total): total is None when the server does not say."""
        file = Path(file)
        with self.open(url) as answer:
            length = answer.headers.get('Content-Length')
            total = int(length) if length else None
            if total and total > shutil.disk_usage(file.parent).free:
                raise OSError(errno.ENOSPC, f'{os.strerror(errno.ENOSPC)}, {total} bytes are needed for the download', str(file.parent))
            done = 0
            with file.open('xb') as out:
                while block := answer.read(1 << 20):
                    out.write(block)
                    done += len(block)
                    if progress:
                        progress(done, total)
        if total is not None and done != total:
            raise OSError(f'The download stopped after {done} of {total} bytes')
        return done

    def upload(self, url, file, offset, length, progress=None):
        """PUT a piece of an open file and give the ETag of the answer. The server checks the piece against its hash."""
        digest, piece = hashlib.md5(usedforsecurity=False), _Part(file, offset, length, None)
        while block := piece.read(1 << 20):
            digest.update(block)
        headers = {'Content-Length': str(length), 'Content-Type': '', 'Content-MD5': base64.b64encode(digest.digest()).decode()}
        with self.open(url, method='PUT', body=_Part(file, offset, length, progress), headers=headers) as answer:
            return answer.headers.get('ETag')
