"""A browser's side of WebTransport, played by aioquic, an independent
HTTP/3 implementation: it opens a session on the server at the port given,
sends on a two-way stream and as a datagram, and waits for the server's
answers on that stream, on a one-way stream of the server's, and as a
datagram. Then it sends 200,000 bytes at once and waits for the server to say
that all came. Prints `webtransport: answered` and exits 0 when it did.
It also asks of the server's certificate what a browser pinning it by hash
asks: a P-256 key, at most 14 days of validity, and extensions. Without its
packages it says `webtransport: not played` and which is missing.

usage: webtransport_client.py <port>
"""
import asyncio
import ssl
import sys
from datetime import timedelta

try:
    from cryptography import x509
    from cryptography.hazmat.primitives.asymmetric import ec
    from aioquic.asyncio.client import connect
    from aioquic.asyncio.protocol import QuicConnectionProtocol
    from aioquic.h3.connection import H3_ALPN, FrameType, H3Connection, H3Stream
    from aioquic.h3.events import DatagramReceived, HeadersReceived, WebTransportStreamDataReceived
    from aioquic.quic.configuration import QuicConfiguration
except ImportError as missing:
    sys.exit(f"webtransport: not played, {missing}")


def refused_by_hash(certificate):
    """Why a browser would refuse to pin `certificate` by its hash, or None.
    Chromium also refuses a certificate without extensions."""
    key = certificate.public_key()
    if not isinstance(key, ec.EllipticCurvePublicKey) or key.curve.name != "secp256r1":
        return "its key is not P-256"
    # cryptography 42 renamed the bounds; the older names are gone in 45.
    after = getattr(certificate, "not_valid_after_utc", None) or certificate.not_valid_after
    before = getattr(certificate, "not_valid_before_utc", None) or certificate.not_valid_before
    if after - before > timedelta(days=14):
        return "it is valid for more than 14 days"
    try:
        certificate.extensions.get_extension_for_class(x509.SubjectAlternativeName)
    except x509.ExtensionNotFound:
        return "it names no subject alternative name"
    return None


class Browser(QuicConnectionProtocol):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.http = H3Connection(self._quic, enable_webtransport=True)
        self.status = asyncio.get_event_loop().create_future()
        self.answers = {}
        self.all_answered = asyncio.Event()
        self.all_taken = asyncio.Event()

    def quic_event_received(self, event):
        for http_event in self.http.handle_event(event):
            if isinstance(http_event, HeadersReceived) and not self.status.done():
                self.status.set_result(dict(http_event.headers).get(b":status"))
            elif isinstance(http_event, WebTransportStreamDataReceived):
                key = "two-way" if http_event.stream_id % 4 == 0 else "one-way"
                self.answers[key] = self.answers.get(key, b"") + http_event.data
            elif isinstance(http_event, DatagramReceived):
                self.answers["datagram"] = http_event.data
        if (
            self.answers.get("two-way") == b"pong"
            and self.answers.get("one-way") == b"hello"
            and self.answers.get("datagram") == b"back"
        ):
            self.all_answered.set()
        if self.answers.get("two-way") == b"pongall":
            self.all_taken.set()


async def main(port):
    configuration = QuicConfiguration(is_client=True, alpn_protocols=H3_ALPN, max_datagram_frame_size=65536)
    # The server's identity is pinned by hash in a browser; here it is not
    # what is under test.
    configuration.verify_mode = ssl.CERT_NONE
    async with connect("127.0.0.1", port, configuration=configuration, create_protocol=Browser) as browser:
        session = browser._quic.get_next_available_stream_id()
        browser.http.send_headers(
            stream_id=session,
            headers=[
                (b":method", b"CONNECT"),
                (b":protocol", b"webtransport"),
                (b":scheme", b"https"),
                (b":authority", f"127.0.0.1:{port}".encode()),
                (b":path", b"/rawframe"),
            ],
        )
        browser.transmit()
        refused = refused_by_hash(browser._quic.tls._peer_certificate)
        if refused is not None:
            print(f"webtransport: a browser would not pin the certificate: {refused}")
            return 1
        status = await asyncio.wait_for(browser.status, 5)
        if status != b"200":
            print(f"webtransport: refused with {status}")
            return 1
        stream = browser.http.create_webtransport_stream(session)
        # aioquic does not mark a two-way stream it opened as the session's,
        # so it would read the answer as HTTP/3 frames; a browser reads it as
        # the stream's bytes, and so must this. The stream table is reached
        # directly: 0.9 and 1.x differ in how they hand a stream out.
        opened = browser.http._stream.setdefault(stream, H3Stream(stream))
        opened.frame_type = FrameType.WEBTRANSPORT_STREAM
        opened.session_id = session
        browser._quic.send_stream_data(stream, b"ping")
        browser.http.send_datagram(session, b"dgram")
        browser.transmit()
        try:
            await asyncio.wait_for(browser.all_answered.wait(), 5)
            # More than the server holds unread, and it reads none of it at
            # first: its flow control has this side wait.
            browser._quic.send_stream_data(stream, bytes(200_000))
            browser.transmit()
            await asyncio.wait_for(browser.all_taken.wait(), 10)
        except TimeoutError:
            print(f"webtransport: only {browser.answers}")
            return 1
        print("webtransport: answered")
        return 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main(int(sys.argv[1]))))
