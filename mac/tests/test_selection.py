from podsync.models import Episode, Show
from podsync.selection import choose


def ep(n, **state):
    return Episode(id=str(n), show_id="s", title=str(n), url="", filename="", sort_key=n, **state)


def ids(episodes, keep=3, on_player=(), enabled=True):
    show = Show("s", "", "", "", keep=keep, enabled=enabled)
    return [int(e.id) for e in choose(show, episodes, on_player)]


def test_newest_up_to_limit():
    assert ids([ep(n) for n in range(1, 6)]) == [5, 4, 3]


def test_choices_by_hand_do_not_count_toward_limit():
    assert ids([ep(1, pinned=True), ep(2, added=True), ep(3), ep(4), ep(5)], keep=2) == [5, 4, 2, 1]


def test_pinned_stay_when_finished_but_added_do_not():
    assert ids([ep(1, pinned=True, finished=True), ep(2, added=True, finished=True)], keep=0) == [1]


def test_finished_makes_room_for_older():
    assert ids([ep(1), ep(2), ep(3), ep(4, finished=True)], keep=2) == [3, 2]


def test_leaving_one_out_does_not_bring_in_an_older_one():
    assert ids([ep(1), ep(2), ep(3, skipped=True), ep(4)], keep=2) == [4]


def test_in_progress_on_player_is_not_displaced():
    assert ids([ep(1, position_s=60), ep(2), ep(3), ep(4)], keep=2, on_player={"1"}) == [4, 1]


def test_in_progress_but_not_on_player_has_no_priority():
    assert ids([ep(1, position_s=60), ep(2), ep(3)], keep=2) == [3, 2]


def test_in_progress_still_respects_limit_and_skip():
    episodes = [ep(1, position_s=9), ep(2, position_s=9), ep(3, position_s=9, skipped=True)]
    assert ids(episodes, keep=1, on_player={"1", "2", "3"}) == [2]


def test_zero_limit_and_disabled_show():
    assert ids([ep(1)], keep=0) == []
    assert ids([ep(1), ep(2, pinned=True)], enabled=False) == []
