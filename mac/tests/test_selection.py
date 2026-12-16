from podsync.models import Episode
from podsync.selection import choose


def ep(n, **state):
    return Episode(id=str(n), show_id="s", title=str(n), url="", filename="", sort_key=n, **state)


def ids(episodes, keep=3, on_player=()):
    return [int(e.id) for e in choose(episodes, keep, on_player)]


def test_newest_up_to_limit():
    assert ids([ep(n) for n in range(1, 6)]) == [5, 4, 3]


def test_pinned_do_not_count_toward_limit():
    assert ids([ep(1, pinned=True), ep(2), ep(3), ep(4)], keep=2) == [4, 3, 1]


def test_pinned_stay_when_finished():
    assert ids([ep(1, pinned=True, finished=True)], keep=0) == [1]


def test_finished_and_skipped_make_room_for_older():
    assert ids([ep(1), ep(2), ep(3, skipped=True), ep(4, finished=True)], keep=2) == [2, 1]


def test_in_progress_on_player_is_not_displaced():
    episodes = [ep(1, position_s=60), ep(2), ep(3), ep(4)]
    assert ids(episodes, keep=2, on_player={"1"}) == [4, 1]


def test_in_progress_but_not_on_player_has_no_priority():
    assert ids([ep(1, position_s=60), ep(2), ep(3)], keep=2) == [3, 2]


def test_in_progress_still_respects_limit_and_skip():
    episodes = [ep(1, position_s=9), ep(2, position_s=9), ep(3, position_s=9, skipped=True)]
    assert ids(episodes, keep=1, on_player={"1", "2", "3"}) == [2]


def test_zero_limit():
    assert ids([ep(1)], keep=0) == []
