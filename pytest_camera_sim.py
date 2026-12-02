# tests for the camera module firmware, running in qemu (esp32-s3) with a fake camera and fake server
# the test plays the main controller: it sends frames with "link <hex>" and reads the module's "LINK> <hex>" lines
# frame format from zb_link_proto.py, written separately from the c code, so a mismatch fails here
import os
import sys
import time

import pexpect
import pytest
from pytest_embedded import Dut

import zb_link_proto as zl

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, 'tools'))
import capture_photos  # noqa: E402  my laptop script, reused so the test checks the same path i use on the bench

TEST_FRAME = open(os.path.join(HERE, 'components', 'cam_source', 'test_frame.jpg'), 'rb').read()


def send(dut: Dut, line: str) -> None:
    # type one console command and wait for that command's "SIM ok"
    dut.write(line)
    dut.expect('SIM ok ' + line.split()[0], timeout=5)


def log_text(dut: Dut) -> str:
    with open(dut.logfile, errors='replace') as f:
        return f.read()


def logged(dut: Dut, text: str, timeout: float = 5) -> None:
    # checks the board printed text at some point, by reading its whole log file
    # (next_frame() reads past log lines to get to a frame, and which line comes first depends on how
    # fast the computer is, so expect() can miss a line that was already passed)
    end = time.time() + timeout
    while time.time() < end:
        if text in log_text(dut):
            return
        time.sleep(0.2)
    raise AssertionError(f'{text!r} never showed up in {dut.logfile}')


def boot(dut: Dut) -> None:
    dut.expect_exact('SIM ready', timeout=60)
    dut.expect_exact('camera: ready', timeout=10)


def request_photo(dut: Dut, seq: int, item: int) -> None:
    # the main controller asks for a photo, and the module has to ack that exact frame
    zl.send_frame(dut, zl.photo_req(seq=seq, item=item))
    _, ack = zl.next_frame(dut)
    assert ack['type'] == zl.ACK and ack['acked_seq'] == seq, ack


def next_result(dut: Dut, timeout: float = 10) -> dict:
    _, res = zl.next_frame(dut, timeout=timeout)
    assert res['type'] == zl.RESULT, res
    return res


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32s3'], indirect=True)
def test_snap_matches_test_frame(dut: Dut, tmp_path, monkeypatch) -> None:
    boot(dut)
    dut.write('snap')
    start = dut.expect(r'JPEG_START (\d+) (\d+)\r?\n', timeout=10)
    num, size = int(start.group(1)), int(start.group(2))
    body = dut.expect_exact('JPEG_END', timeout=30, return_what_before_match=True).decode()
    hex_lines = [ln.strip() for ln in body.splitlines() if ln.strip()]

    monkeypatch.chdir(tmp_path)                   # capture_photos saves into the current folder
    name, data = capture_photos.save_photo(num, size, hex_lines, 0)
    assert name == 'photo_001.jpg'                # no _BAD suffix: right size, starts like a jpeg
    assert data == TEST_FRAME                     # byte for byte what's built into the firmware


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32s3'], indirect=True)
def test_photo_request_ack_and_result(dut: Dut) -> None:
    boot(dut)
    send(dut, 'server 2 87')
    request_photo(dut, seq=1, item=1)
    dut.expect_exact('item 1 photo requested', timeout=5)
    dut.expect_exact(f'item 1 photo 160x120, {len(TEST_FRAME)} bytes', timeout=5)

    res = next_result(dut)
    assert (res['item'], res['status'], res['class_id'], res['confidence']) == (1, zl.RESULT_OK, 2, 87), res
    assert res['jpeg_bytes'] == len(TEST_FRAME), res
    zl.send_frame(dut, zl.ack(seq=2, acked_seq=res['seq']))
    dut.expect_exact('item 1 result acked (try 1)', timeout=5)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32s3'], indirect=True)
def test_resent_request_takes_one_photo(dut: Dut) -> None:
    boot(dut)
    send(dut, 'server 4 60')
    send(dut, 'server 5 70')                      # a second answer is queued, so a second photo would use it
    req = zl.photo_req(seq=7, item=3)
    zl.send_frame(dut, req)
    zl.send_frame(dut, req)                       # the main controller resent it (its first ack got lost)

    # two acks (one per copy) and one result, in whatever order the tasks print them
    frames = [zl.next_frame(dut)[1] for _ in range(3)]
    acks = [f for f in frames if f['type'] == zl.ACK]
    results = [f for f in frames if f['type'] == zl.RESULT]
    assert [a['acked_seq'] for a in acks] == [7, 7], frames
    assert len(results) == 1 and results[0]['class_id'] == 4, frames
    logged(dut, 'item 3 request came in again, already on it')
    assert log_text(dut).count('item 3 photo requested') == 1    # one photo for both copies

    zl.send_frame(dut, zl.ack(seq=1, acked_seq=results[0]['seq']))
    dut.expect_exact('item 3 result acked (try 1)', timeout=5)
    with pytest.raises(pexpect.TIMEOUT):          # no second photo for the resend
        dut.expect(zl.LINK_LINE, timeout=4)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32s3'], indirect=True)
def test_camera_and_server_failures(dut: Dut) -> None:
    boot(dut)
    cases = [
        ('cam fail', zl.RESULT_CAMERA_FAIL, 0, 'item 1 no photo, the camera didn\'t give one'),
        ('cam garbage', zl.RESULT_CAMERA_FAIL, 0, 'item 2 photo is not a jpeg (starts with 00 00)'),
        ('server fail', zl.RESULT_SERVER_FAIL, len(TEST_FRAME), 'fake server failed the upload'),
        (None, zl.RESULT_SERVER_FAIL, len(TEST_FRAME), 'fake server has no answer queued'),
    ]
    for item, (command, status, jpeg_bytes, log) in enumerate(cases, start=1):
        if command:
            send(dut, command)
        request_photo(dut, seq=item, item=item)
        dut.expect_exact(log, timeout=5)
        res = next_result(dut)
        assert (res['item'], res['status'], res['jpeg_bytes']) == (item, status, jpeg_bytes), res
        zl.send_frame(dut, zl.ack(seq=100 + item, acked_seq=res['seq']))
        dut.expect_exact(f'item {item} result acked (try 1)', timeout=5)


@pytest.mark.qemu
@pytest.mark.parametrize('target', ['esp32s3'], indirect=True)
def test_result_resent_until_acked(dut: Dut) -> None:
    boot(dut)
    send(dut, 'server 1 99')
    request_photo(dut, seq=1, item=1)
    first = next_result(dut)
    dut.expect_exact('item 1 result: no ack on try 1 of 3', timeout=5)   # i "lost" the first one
    again = next_result(dut)
    assert again == first, (again, first)                                # a resend: same seq, same content
    zl.send_frame(dut, zl.ack(seq=2, acked_seq=again['seq']))
    dut.expect_exact('item 1 result acked (try 2)', timeout=5)

    # item 2: the main controller never answers. the module gives up after 3 tries and keeps running
    send(dut, 'server 1 99')
    request_photo(dut, seq=3, item=2)
    for _ in range(3):
        next_result(dut)
    dut.expect_exact('item 2 result never acked, main controller isn\'t answering', timeout=5)
    send(dut, 'server 3 40')
    request_photo(dut, seq=4, item=3)                                    # still answers the next request
    assert next_result(dut)['class_id'] == 3
