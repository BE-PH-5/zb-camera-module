# both boards at once: zotbinscore2 (main controller, esp32) and this camera module (esp32-s3), each in its own qemu
# the test is the radio: it reads a frame one board prints ("LINK> <hex>") and types it into the other ("link <hex>")
# that also lets it lose or repeat frames on purpose, like a real radio sometimes does
#
# needs a zotbinscore2 qemu build (branch qemu-sim, built with sdkconfig.qemu) in a folder next to this repo.
# the first app path is that folder, the second is this repo:
#   pytest pytest_two_boards.py --embedded-services "idf,qemu|idf,qemu" --app-path "../zbcore2|." -v
import time

import pexpect
import pytest
from pytest_embedded import Dut

import zb_link_proto as zl

# the id keeps "|" out of the test name: pytest-embedded makes a log folder named after the test,
# and windows doesn't allow "|" in folder names
TWO_BOARDS = pytest.mark.parametrize('count, target', [(2, 'esp32|esp32s3')], indirect=True, ids=['main_esp32+camera_esp32s3'])


def boot(main: Dut, cam: Dut) -> None:
    main.expect_exact('SIM ready', timeout=60)
    cam.expect_exact('SIM ready', timeout=60)
    cam.expect_exact('camera: ready', timeout=10)


def send(dut: Dut, line: str) -> None:
    dut.write(line)
    dut.expect('SIM ok ' + line.split()[0], timeout=5)


def relay(src: Dut, dst: Dut, drop: bool = False, twice: bool = False) -> dict:
    # carries the next frame src prints over to dst. drop = the radio lost it, twice = it arrived two times
    raw, msg = zl.next_frame(src)
    if not drop:
        zl.send_frame(dst, raw)
        if twice:
            zl.send_frame(dst, raw)
    return msg


def logged(dut: Dut, text: str, timeout: float = 5) -> None:
    # checks the board printed text at some point, by reading its whole log file
    # (relay() reads past log lines to get to the next frame, so expect() can't find those lines afterwards)
    end = time.time() + timeout
    while time.time() < end:
        with open(dut.logfile, errors='replace') as f:
            if text in f.read():
                return
        time.sleep(0.2)
    raise AssertionError(f'{text!r} never showed up in {dut.logfile}')


def drop_item(main: Dut) -> None:
    # an item falls through the beam. no waiting for "SIM ok beam", the photo request can print first
    send(main, 'dist 450 450 450 450 450')
    main.write('beam 50')


@pytest.mark.qemu
@TWO_BOARDS
def test_item_gets_photo_and_class(dut: tuple[Dut, Dut]) -> None:
    main, cam = dut
    boot(main, cam)
    send(cam, 'server 2 87')
    drop_item(main)

    # pass every frame along as soon as it shows up, like the radio would, and check the logs after
    assert relay(main, cam)['type'] == zl.PHOTO_REQ
    assert relay(cam, main)['type'] == zl.ACK
    res = relay(cam, main)
    assert (res['type'], res['item'], res['class_id']) == (zl.RESULT, 1, 2), res
    assert relay(main, cam)['type'] == zl.ACK

    logged(main, 'item 1 photo request acked (try 1)')
    logged(main, 'item 1  class 2  (87%)  photo 2443 bytes')
    logged(main, 'item 1  fullness 46%', timeout=10)
    logged(cam, 'item 1 result acked (try 1)')


@pytest.mark.qemu
@TWO_BOARDS
def test_lost_and_doubled_frames(dut: tuple[Dut, Dut]) -> None:
    main, cam = dut
    boot(main, cam)
    send(cam, 'server 3 55')
    send(cam, 'server 9 9')                       # only used if a second photo gets taken, which would be a bug
    drop_item(main)

    relay(main, cam, drop=True)                   # the first photo request is lost
    relay(main, cam, twice=True)                  # the resend (same seq) arrives twice

    # the camera answers with an ack per copy plus one result, in whatever order. pass them all to main,
    # and pass main's ack for the result back twice (the radio doubled that one too)
    seen = []
    for _ in range(3):
        m = relay(cam, main)
        seen.append(m['type'])
        if m['type'] == zl.RESULT:
            assert (m['item'], m['class_id']) == (1, 3), m
            assert relay(main, cam, twice=True)['type'] == zl.ACK
    assert sorted(seen) == [zl.ACK, zl.ACK, zl.RESULT], seen

    logged(main, 'item 1 no ack on try 1 of 3')
    logged(main, 'item 1 photo request acked (try 2)')
    logged(cam, 'item 1 request came in again, already on it')
    logged(main, 'item 1  class 3  (55%)  photo 2443 bytes')
    logged(cam, 'item 1 result acked (try 1)')
    with pytest.raises(pexpect.TIMEOUT):          # one photo for one item: nothing else goes out
        cam.expect(zl.LINK_LINE, timeout=4)


@pytest.mark.qemu
@TWO_BOARDS
def test_camera_module_offline_then_back(dut: tuple[Dut, Dut]) -> None:
    main, cam = dut
    boot(main, cam)

    # item 1: the camera module is out of range, nothing gets through
    drop_item(main)
    for _ in range(3):
        relay(main, cam, drop=True)
    logged(main, "stage 'camera' failed: ESP_ERR_TIMEOUT")
    logged(main, 'item 1  fullness 46%', timeout=10)  # still counted

    # item 2: it's back
    send(cam, 'server 1 90')
    drop_item(main)
    assert relay(main, cam)['item'] == 2
    assert relay(cam, main)['type'] == zl.ACK
    res = relay(cam, main)
    assert (res['item'], res['class_id']) == (2, 1), res
    relay(main, cam)
    logged(main, 'item 2  class 1  (90%)  photo 2443 bytes')
