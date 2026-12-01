# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for `task start` (task_start, task_cli): real git in a temporary workspace with a bare remote, an in-memory
GitHub with real claim cards, and a clock nobody waits on.

The workspace is the layout of docs/guides/workspace.md: `<ws>/repos/coney` is the main checkout, units go to
`<ws>/worktrees/coney/<task>/` and `<ws>/scratch/<task>/` holds the task file, the unit record and the stamp log.
"""

import argparse
import json
import shutil
import subprocess
from dataclasses import replace
from pathlib import Path

import pytest
from audit_support import CONVENTIONS
from claim_support import Clock, FakeGitHub, plant_claim
from conventions_support import REPO, with_networking_place, with_renderer_place
from git_support import git

from coney_tools import stamps, task_cli, task_overlap, task_slots, task_start, unit
from coney_tools.config import ConfigError
from coney_tools.conventions import Conventions
from coney_tools.issue_claim_model import Card, parse_time, render_card
from coney_tools.task_file import TaskFile, parse_task_file, render_task_file
from coney_tools.task_start import StartEnv, StartRequest, start_task
from coney_tools.unit_record import UnitRecord, read_record, write_record

TASK = "10-fix-the-fight-goal"
USER = "Ryubara"
AGENT = {"id": "agent-7", "type": "engineer", "model": "Claude Sonnet 5.5"}
WHO = {"kind": "tool", "tool": "coney-tools task start", "agent": AGENT, "source": "hook"}
RULES = CONVENTIONS.stamps


class World:
    """A workspace with a main checkout and a bare origin, GitHub with one claimed issue, and a clock."""

    def __init__(self, tmp_path: Path) -> None:
        self.tmp = tmp_path
        self.ws = tmp_path / "ws"
        self.main = self.ws / "repos" / "coney"
        self.scratch = self.ws / "scratch"
        self.origin = tmp_path / "origin.git"
        self.origin.mkdir()
        git(self.origin, "init", "-q", "--bare", "-b", "main")
        self.main.mkdir(parents=True)
        git(self.main, "init", "-q", "-b", "main")
        (self.main / "coney.local.example.toml").write_text("", encoding="utf-8")
        (self.main / ".github").mkdir()
        shutil.copy(REPO / ".github" / "conventions.yml", self.main / ".github" / "conventions.yml")
        (self.main / "README.md").write_text("Coney\n", encoding="utf-8")
        git(self.main, "add", "-A")
        git(self.main, "commit", "-q", "-m", "base")
        git(self.main, "remote", "add", "origin", str(self.origin))
        git(self.main, "push", "-q", "origin", "main")
        self.clock = Clock()
        self.github = FakeGitHub(self.clock)
        self.github.add_issue(10, title="gameplay: Fix the fight goal")
        #: The committed rules with no place kept for networking, so the numbers of a machine of 4 hold (see
        #: `with_networking_place`); the networking and renderer tests set the committed minimum.
        self.conventions: Conventions = with_renderer_place(with_networking_place(CONVENTIONS, 0), 0)
        #: The machine's build slots: 4 places with two units per build slot.
        self.build_slots = 2
        self.output: list[str] = []
        self.posted: list[tuple[int, str]] = []
        original = self.github.post_command

        def record(number: int, body: str) -> int:
            self.posted.append((number, body))
            return original(number, body)

        self.github.post_command = record  # type: ignore[method-assign]

    # -- the scene

    def claim(
        self,
        issue: int = 10,
        task: str = TASK,
        login: str = USER,
        exempt: bool = False,
        studio: bool = False,
        networking: bool = False,
        renderer: bool = False,
    ) -> None:
        """A held claim, as `task create` leaves it; `exempt` when the issue carries the `workflow` label, `studio` the
        Studio label, `networking` the networking label, `renderer` the renderer label."""
        if issue not in self.github.items:
            self.github.add_issue(issue)
        plant_claim(
            self.github, issue, login, task=task, exempt=exempt, studio=studio, networking=networking, renderer=renderer
        )

    def task_file(self, task: str = TASK, **changes: object) -> Path:
        """Write the task file of `task` the way `task create` does; returns its path."""
        values: dict[str, object] = {
            "task": task,
            "issues": (10,),
            "kind": "feature",
            "claimant": USER,
            "claimed_at": self.clock.now(),
            "scope": ("src/ai/",),
            "terms": (),
        }
        values.update(changes)
        path = self.scratch / task / self.conventions.tasks.file
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(render_task_file(TaskFile(**values)), encoding="utf-8")  # type: ignore[arg-type]
        return path

    def ready(
        self,
        task: str = TASK,
        issues: tuple[int, ...] = (10,),
        workflow: bool = False,
        studio: bool = False,
        networking: bool = False,
        renderer: bool = False,
        **changes: object,
    ) -> None:
        """A claimed task with its task file: what `task start` needs; `workflow`, `studio`, `networking` or `renderer`
        labels its issues."""
        for number in issues:
            self.claim(number, task, exempt=workflow, studio=studio, networking=networking, renderer=renderer)
        self.task_file(task, issues=issues, **changes)

    def push_to_origin(self, name: str = "later.txt") -> str:
        """Another person lands a commit on origin/main; returns its hash."""
        other = self.tmp / "other"
        if not other.exists():
            subprocess.run(["git", "clone", "-q", str(self.origin), str(other)], check=True, capture_output=True)
        (other / name).write_text("more\n", encoding="utf-8")
        git(other, "add", "-A")
        git(other, "commit", "-q", "-m", "later")
        git(other, "push", "-q", "origin", "main")
        return git(other, "rev-parse", "HEAD").strip()

    # -- running

    def env(self) -> StartEnv:
        """The environment of `start_task`."""
        return StartEnv(
            root=self.main,
            remote=self.github,
            conventions=self.conventions,
            scratch=self.scratch,
            now=self.clock.now,
            who=lambda: dict(WHO),
            out=self.output.append,
            build_slots=self.build_slots,
        )

    def run(self, task: str = TASK, **request: object) -> int:
        """Run `start_task`."""
        return start_task(StartRequest(task=task, **request), self.env())  # type: ignore[arg-type]

    def said(self) -> str:
        """Everything printed."""
        return "\n".join(self.output)

    def worktree(self, task: str = TASK) -> Path:
        """Where the unit's worktree goes."""
        return self.ws / "worktrees" / "coney" / task

    def record(self, task: str = TASK) -> UnitRecord:
        """The unit record of a task."""
        return read_record(self.scratch / task / self.conventions.tasks.start.unit_file)

    def log(self, task: str = TASK) -> stamps.Report:
        """The stamp log of a task."""
        return stamps.verify(self.scratch / task / "stamps", RULES)

    def branches(self) -> list[str]:
        """The local branches."""
        return git(self.main, "branch", "--format=%(refname:short)").split()


@pytest.fixture
def world(tmp_path: Path) -> World:
    return World(tmp_path)


# --- the unit: branch, worktree, scratch ----------------------------------------------------------------------------


# --- the pending work that overlaps the unit -------------------------------------------------------------------------


def test_a_start_reports_the_pending_work_and_hands_the_new_unit_to_the_reader(world: World) -> None:
    world.ready()
    asked: list[tuple[str, UnitRecord | None, bool]] = []

    def overlap(task: TaskFile, record: UnitRecord | None, write: bool) -> list[str]:
        asked.append((task.task, record, write))
        return ["pending work that overlaps: 1", "    - PR #7 (open pull request) `t`: shares src/ai/x.cpp"]

    env = world.env()
    env.overlap = overlap
    assert start_task(StartRequest(task=TASK), env) == 0
    [(name, record, write)] = asked
    # The new unit's record (before `/progress` was posted, so not the final file) is what the reader gets.
    assert (name, write) == (TASK, True) and record is not None
    assert replace(record, progress_posted=True) == world.record()
    text = world.said()
    assert "pending work that overlaps: 1" in text and "PR #7" in text
    # The overlap lines come before the pointer to the next step.
    assert text.index("PR #7") < text.index("next: work in the worktree")


def test_a_dry_run_reads_the_pending_work_but_records_nothing(world: World) -> None:
    world.ready()
    asked: list[tuple[UnitRecord | None, bool]] = []

    def overlap(task: TaskFile, record: UnitRecord | None, write: bool) -> list[str]:
        asked.append((record, write))
        return ["pending work that overlaps: none"]

    env = world.env()
    env.overlap = overlap
    assert start_task(StartRequest(task=TASK, dry_run=True), env) == 0
    assert asked == [(None, False)] and "dry run: pending work that overlaps: none" in world.said()


def test_a_pending_work_read_that_fails_is_a_note_and_the_start_still_succeeds(world: World) -> None:
    world.ready()

    def broken(task: TaskFile, record: UnitRecord | None, write: bool) -> list[str]:
        raise ConfigError("cannot reach GitHub")

    env = world.env()
    env.overlap = broken
    assert start_task(StartRequest(task=TASK), env) == 0
    assert "pending work that overlaps: not read (cannot reach GitHub)" in world.said()
    assert world.record().task == TASK


def test_a_start_writes_the_pending_work_into_the_task_file(world: World) -> None:
    world.ready(scope=("docs/guides/",))
    other = world.scratch / "other-unit"
    other.mkdir()
    reads = task_overlap.OverlapEnv(
        scratch=world.scratch,
        conventions=world.conventions,
        gh=lambda arguments: json.dumps(
            [
                {
                    "number": 5,
                    "title": "docs: Add a page",
                    "headRefName": "b5",
                    "isCrossRepository": False,
                    "isDraft": False,
                    "files": [{"path": "docs/guides/a.md"}],
                }
            ]
        ),
        now=world.clock.now,
        change_of=lambda record: task_overlap.Change(),
    )
    env = world.env()
    env.overlap = lambda task, record, write: task_overlap.start_lines(
        reads, task, record, write, world.scratch / task.task / "TASK.md"
    )
    assert start_task(StartRequest(task=TASK), env) == 0
    section = task_overlap.get_section((world.scratch / TASK / "TASK.md").read_text(encoding="utf-8"))
    assert section is not None and "PR #5 (open pull request) `docs: Add a page`: shares docs/guides/a.md" in section
    assert "pending work that overlaps: 1 (written to TASK.md)" in world.said()
    parse_task_file((world.scratch / TASK / "TASK.md").read_text(encoding="utf-8"), world.conventions.tasks)


def test_a_started_task_has_its_branch_and_worktree_in_the_workspace_layout(world: World) -> None:
    world.ready()
    assert world.run() == 0
    tree = world.worktree()
    assert tree.is_dir() and (tree / "README.md").is_file()
    # The layout is the one the conventions name (workspace.worktrees), not a second copy of it.
    template = world.conventions.workspace.worktrees.replace("<branch>", TASK)
    assert (world.main / template).resolve() == tree.resolve()
    assert TASK in world.branches()
    assert git(tree, "rev-parse", "--abbrev-ref", "HEAD").strip() == TASK
    assert git(tree, "status", "--porcelain").strip() == ""
    # The branch does not track origin/main: a push of it is the release's business, not git status noise.
    assert "[origin" not in git(tree, "status", "-sb")


def named_once(world: World, text: str) -> None:
    """The unit's worktree and its scratch folder each appear in `text` exactly once."""
    assert text.count(str(world.worktree())) == 1, text
    assert text.count(str(world.scratch / TASK)) == 1, text


def test_the_closing_output_names_the_worktree_and_the_scratch_folder_once_each(world: World) -> None:
    world.ready()
    assert world.run() == 0
    named_once(world, world.said())
    # The last line still says what to do next, without repeating the folder printed above it.
    assert world.output[-1].startswith("next: work in the worktree")


def test_a_rerun_of_a_started_task_names_each_folder_once_too(world: World) -> None:
    world.ready()
    assert world.run() == 0
    world.output.clear()
    assert world.run() == 0
    assert "already started" in world.said()
    named_once(world, world.said())


def test_a_fix_start_names_the_parents_worktree_and_the_scratch_folder_once_each(world: World) -> None:
    started_parent(world)
    fix_file(world)
    world.output.clear()
    assert world.run(FIX) == 0
    text = world.said()
    assert text.count(str(world.worktree())) == 1 and text.count(str(world.scratch / FIX)) == 1, text


def test_the_branch_starts_at_the_tip_of_the_default_branch_after_a_fetch(world: World) -> None:
    world.ready()
    tip = world.push_to_origin()
    assert world.run() == 0
    assert git(world.worktree(), "rev-parse", "HEAD").strip() == tip
    record = world.record()
    assert (record.base_ref, record.base_commit) == ("origin/main", tip)


def test_no_fetch_starts_from_the_ref_as_it_is(world: World) -> None:
    world.ready()
    before = git(world.main, "rev-parse", "origin/main").strip()
    world.push_to_origin()
    assert world.run(fetch=False) == 0
    assert git(world.worktree(), "rev-parse", "HEAD").strip() == before


def test_a_base_and_a_remote_can_be_named(world: World) -> None:
    world.ready()
    git(world.main, "branch", "release", "main")
    assert world.run(base="release", fetch=False) == 0
    assert world.record().base_ref == "release"
    world.ready(task="11-other", issues=(11,))
    with pytest.raises(ConfigError, match=r"git fetch nowhere main.*--no-fetch"):
        world.run("11-other", remote="nowhere")
    assert not world.worktree("11-other").exists() and "11-other" not in world.branches()
    assert not (world.scratch / "11-other" / "unit.json").exists()


def test_a_base_that_is_not_a_commit_is_refused_before_anything_is_made(world: World) -> None:
    world.ready()
    with pytest.raises(ConfigError, match="no-such-ref"):
        world.run(base="no-such-ref", fetch=False)
    assert not world.worktree().exists() and TASK not in world.branches() and not world.posted


def test_the_unit_record_says_where_the_work_is(world: World) -> None:
    world.ready()
    assert world.run() == 0
    record = world.record()
    assert (record.task, record.kind, record.issues, record.claimant) == (TASK, "feature", (10,), USER)
    assert record.branch == TASK and record.worktree.resolve() == world.worktree().resolve()
    assert record.base_commit == git(world.main, "rev-parse", "origin/main").strip()
    assert record.started == world.clock.now() and record.parent == "" and record.progress_posted is True
    assert record.log_task == TASK


# --- the stamps -----------------------------------------------------------------------------------------------------
def test_assigned_then_claimed_are_the_first_stamps_of_the_log(world: World) -> None:
    world.ready(issues=(10, 11), scope=("src/ai/", "0x00322b78"))
    assert world.run() == 0
    report = world.log()
    assert report.ok and [s.step for s in report.stamps] == ["assigned", "claimed"]
    assigned, claimed = report.stamps
    base = git(world.main, "rev-parse", "origin/main").strip()
    assert assigned.task == claimed.task == TASK and assigned.result == claimed.result == "pass"
    assert assigned.detail == {
        "issues": [10, 11],
        "kind": "feature",
        "claimant": USER,
        "claimed_at": "2026-10-22T12:00:00Z",
    }
    assert claimed.commit == assigned.commit == base and claimed.covers == {"base": base}
    assert claimed.detail == {"branch": TASK, "base_ref": "origin/main", "kind": "feature", "fix": ""}
    assert claimed.who["agent"] == AGENT and claimed.who["source"] == "hook"


def test_the_assigned_stamp_covers_the_task_file_but_not_its_prose(world: World) -> None:
    path = world.task_file(sections={"Goal": "one"})
    world.claim()
    assert world.run() == 0
    covered = world.log().stamps[0].covers["task_sha256"]
    parsed = parse_task_file(path.read_text(encoding="utf-8"), world.conventions.tasks)
    assert task_start.front_sha256(parsed) == covered
    prose = replace(parsed, sections={**parsed.sections, "Goal": "something else entirely"})
    assert task_start.front_sha256(prose) == covered
    assert task_start.front_sha256(replace(parsed, scope=("src/other/",))) != covered


def test_every_issue_of_the_task_gets_progress_claimed(world: World) -> None:
    world.ready(issues=(10, 11))
    assert world.run() == 0
    assert world.posted == [(10, "/progress claimed"), (11, "/progress claimed")]


# --- what must be true before anything is made ----------------------------------------------------------------------
def untouched(world: World, task: str = TASK) -> bool:
    """Whether a refused start left no branch, worktree, record, stamp or comment."""
    return (
        not world.worktree(task).exists()
        and task not in world.branches()
        and not (world.scratch / task / world.conventions.tasks.start.unit_file).exists()
        and not (world.scratch / task / "stamps").exists()
        and not world.posted
    )


def test_a_task_needs_its_task_file(world: World) -> None:
    assert world.run() == 1
    assert "no task file" in world.said() and "task create" in world.said() and untouched(world)


def test_the_task_file_must_belong_to_the_task(world: World) -> None:
    world.claim()
    world.task_file().write_text(
        render_task_file(
            TaskFile(task="other", issues=(10,), kind="feature", claimant=USER, claimed_at=world.clock.now())
        ),
        encoding="utf-8",
    )
    assert world.run() == 1 and "is the task file of 'other'" in world.said() and untouched(world)


def test_a_damaged_task_file_stops_the_command(world: World) -> None:
    world.task_file().write_text("nothing", encoding="utf-8")
    with pytest.raises(ConfigError, match="does not start with a --- block"):
        world.run()
    assert untouched(world)


def test_the_claim_must_still_be_held_by_the_person_starting(world: World) -> None:
    world.task_file()
    assert world.run() == 1 and "#10: no claim card" in world.said() and untouched(world)
    world.output.clear()
    world.claim(login="alice")
    assert world.run() == 1 and "#10 is claimed by alice, not Ryubara" in world.said() and untouched(world)


def test_a_task_file_of_another_account_is_refused(world: World) -> None:
    world.ready(claimant="alice")
    assert world.run() == 1 and "task file belongs to alice" in world.said() and untouched(world)


def test_the_claim_must_be_for_this_task(world: World) -> None:
    world.claim(task="10-another-name")
    world.task_file()
    assert world.run() == 1 and "was made for the task '10-another-name'" in world.said() and untouched(world)


def test_a_released_claim_is_not_a_claim(world: World) -> None:
    world.task_file()
    released = Card(issue=10, claimant=USER, claimed_at=world.clock.now(), task=TASK, status="released")
    world.github.create_comment(10, render_card(released, world.conventions.claims))
    assert world.run() == 1 and "no claim card" in world.said() and untouched(world)


def test_a_closed_issue_cannot_be_started(world: World) -> None:
    world.ready()
    world.github.items[10].view = replace(world.github.view(10), state="closed")
    assert world.run() == 1 and "#10 is closed" in world.said() and untouched(world)


def test_an_existing_branch_or_folder_is_never_overwritten(world: World) -> None:
    world.ready()
    git(world.main, "branch", TASK, "main")
    assert world.run() == 1 and f"branch '{TASK}' exists already" in world.said()
    assert not world.worktree().exists() and not world.posted
    git(world.main, "branch", "-q", "-D", TASK)
    world.output.clear()
    world.worktree().mkdir(parents=True)
    assert world.run() == 1 and "exists already" in world.said() and not world.posted
    assert TASK not in world.branches()


def test_a_dry_run_makes_and_posts_nothing(world: World) -> None:
    world.ready()
    assert world.run(dry_run=True) == 0
    assert untouched(world)
    said = world.said()
    assert "dry run" in said and TASK in said and "origin/main" in said and str(world.worktree().name) in said


# --- the limits -----------------------------------------------------------------------------------------------------
def test_a_claimant_over_the_limit_of_open_claims_cannot_start(world: World) -> None:
    limit = CONVENTIONS.claims.limits.maintainer
    for number in range(20, 20 + limit):
        world.claim(number, f"task-{number}")
    world.ready()  # one open claim more than a maintainer may hold
    assert world.run() == 1
    said = world.said()
    assert f"holds {limit + 1} open claim(s)" in said and f"{limit} at most for a maintainer" in said
    assert untouched(world)


def test_a_workflow_claim_whose_card_is_stale_does_not_refuse_the_start(world: World) -> None:
    """A burst of label events leaves cards with `exempt: false` until the sweep: the start reads the labels itself."""
    for number in range(20, 20 + CONVENTIONS.claims.limits.maintainer):
        world.github.add_issue(number, labels=("task", "A-tools", "P-high", "S-ready-to-start", "workflow"))
        world.claim(number, f"task-{number}")  # planted cards, without the flag: as stale as they come
    world.ready()  # one more than the limit, if the workflow claims counted
    assert world.run() == 0


def test_a_claimant_at_the_limit_can_start(world: World) -> None:
    """A maintainer's last open claim within `claims.limits.maintainer` is allowed."""
    for number in range(20, 20 + CONVENTIONS.claims.limits.maintainer - 1):
        world.claim(number, f"task-{number}")
    world.ready()  # exactly the limit
    assert world.run() == 0


def test_a_contributor_has_the_smaller_limit(world: World) -> None:
    world.github.permissions[USER] = "read"
    world.github.association_of_actor = "NONE"
    world.claim(20, "a")
    world.claim(21, "b")
    world.ready()
    assert world.run() == 1 and "2 at most for a contributor" in world.said()


def test_issues_of_one_task_are_one_claim(world: World) -> None:
    """The limit less one, beside a task of three issues: at the limit counted once, two over it counted per issue."""
    for number in range(20, 20 + CONVENTIONS.claims.limits.maintainer - 1):
        world.claim(number, f"task-{number}")
    world.ready(issues=(10, 11, 12))
    assert world.run() == 0


# --- starting twice -------------------------------------------------------------------------------------------------
def test_starting_a_started_task_changes_nothing(world: World) -> None:
    world.ready()
    assert world.run() == 0
    tip = git(world.worktree(), "rev-parse", "HEAD").strip()
    stamp_count = len(world.log().stamps)
    posted = len(world.posted)
    world.output.clear()
    world.push_to_origin()
    assert world.run() == 0
    assert "already started" in world.said() and str(world.worktree().name) in world.said()
    assert git(world.worktree(), "rev-parse", "HEAD").strip() == tip
    assert len(world.log().stamps) == stamp_count and len(world.posted) == posted


def test_it_can_be_run_from_inside_a_worktree_too(world: World) -> None:
    world.ready()
    world.ready(task="11-other", issues=(11,))
    assert world.run() == 0
    env = world.env()
    env.root = world.worktree()
    assert start_task(StartRequest(task="11-other", fetch=False), env) == 0
    # The new unit is made beside the others, not inside the worktree it was started from.
    assert world.worktree("11-other").is_dir() and not (world.worktree() / "11-other").exists()


def test_a_start_that_stopped_after_the_worktree_is_finished_by_a_rerun(
    world: World, monkeypatch: pytest.MonkeyPatch
) -> None:
    world.ready()
    real = stamps.append_many
    calls = {"n": 0}

    def broken(*args: object, **kwargs: object) -> list[stamps.Stamp]:
        calls["n"] += 1
        if calls["n"] == 1:
            raise stamps.StampError("disk full")
        return real(*args, **kwargs)  # type: ignore[arg-type]

    monkeypatch.setattr(stamps, "append_many", broken)
    with pytest.raises(stamps.StampError, match="disk full"):
        world.run()
    # The unit exists, with no stamps and no progress yet.
    assert world.worktree().is_dir() and world.record().progress_posted is False and not world.posted
    assert world.run() == 0
    assert [s.step for s in world.log().stamps] == ["assigned", "claimed"]
    assert world.posted == [(10, "/progress claimed")] and world.record().progress_posted is True


def test_a_progress_comment_that_failed_is_posted_by_the_rerun(world: World) -> None:
    world.ready()
    failing = {"on": True}
    original = world.github.post_command

    def flaky(number: int, body: str) -> int:
        if failing["on"]:
            raise ConfigError("cannot write to GitHub with gh (gh api failed: boom)")
        return original(number, body)

    world.github.post_command = flaky  # type: ignore[method-assign]
    assert world.run() == 0
    assert "could not post /progress claimed on #10" in world.said() and world.record().progress_posted is False
    failing["on"] = False
    world.output.clear()
    assert world.run() == 0
    assert world.record().progress_posted is True and len(world.log().stamps) == 2


def lose_worktree(world: World, branch: bool = False) -> None:
    """The worktree of the started unit goes (as `workspace clean` once did), and with `branch` its branch too."""
    git(world.main, "worktree", "remove", "--force", str(world.worktree()))
    if branch:
        git(world.main, "branch", "-D", TASK)


def test_a_record_whose_worktree_is_gone_is_made_again_on_its_branch_and_says_so(world: World) -> None:
    world.ready()
    assert world.run() == 0
    git(world.worktree(), "commit", "-q", "--allow-empty", "-m", "own")
    tip = git(world.worktree(), "rev-parse", "HEAD").strip()
    lose_worktree(world)
    world.output.clear()
    assert world.run() == 0
    said = world.said().replace("\\", "/")
    assert "worktree was gone" in said and f"on its branch {TASK}" in said and "already started" in said
    assert world.worktree().is_dir()
    assert git(world.worktree(), "rev-parse", "--abbrev-ref", "HEAD").strip() == TASK
    assert git(world.worktree(), "rev-parse", "HEAD").strip() == tip


def test_a_record_whose_worktree_and_branch_are_gone_starts_again_from_the_recorded_base(world: World) -> None:
    world.ready()
    assert world.run() == 0
    base = world.record().base_commit
    world.push_to_origin()
    lose_worktree(world, branch=True)
    world.output.clear()
    assert world.run() == 0
    said = world.said()
    assert "worktree was gone" in said and "branch was gone too" in said and base[:12] in said
    assert git(world.worktree(), "rev-parse", "HEAD").strip() == base
    assert git(world.worktree(), "rev-parse", "--abbrev-ref", "HEAD").strip() == TASK
    assert world.record().base_commit == base


def test_the_worktree_made_again_keeps_the_stamps_and_posts_nothing_new(world: World) -> None:
    world.ready()
    assert world.run() == 0
    stamp_count, posted = len(world.log().stamps), len(world.posted)
    lose_worktree(world)
    assert world.run() == 0
    assert len(world.log().stamps) == stamp_count and len(world.posted) == posted


def test_a_dry_run_says_it_would_make_the_worktree_again_and_makes_nothing(world: World) -> None:
    world.ready()
    assert world.run() == 0
    lose_worktree(world, branch=True)
    world.output.clear()
    assert world.run(dry_run=True) == 0
    assert "would make the worktree again" in world.said()
    assert not world.worktree().exists() and TASK not in world.branches()


def test_a_fix_whose_worktree_is_gone_gets_the_parents_branch_back(world: World) -> None:
    started_parent(world)
    fix_file(world)
    assert world.run(FIX) == 0
    lose_worktree(world)
    world.output.clear()
    assert world.run(FIX) == 0
    assert world.worktree().is_dir() and "worktree was gone" in world.said()
    assert git(world.worktree(), "rev-parse", "--abbrev-ref", "HEAD").strip() == TASK


def test_a_fix_whose_branch_is_gone_too_is_refused_since_its_work_would_be_lost(world: World) -> None:
    started_parent(world)
    fix_file(world)
    assert world.run(FIX) == 0
    lose_worktree(world, branch=True)
    world.output.clear()
    assert world.run(FIX) == 1
    assert "branch" in world.said() and "ask the coordinator" in world.said()
    assert not world.worktree().exists()


def not_made(world: World, task: str = TASK) -> bool:
    """Whether no branch, worktree or unit record was made (a log the test planted may be there)."""
    return (
        not world.worktree(task).exists()
        and task not in world.branches()
        and not (world.scratch / task / world.conventions.tasks.start.unit_file).exists()
        and not world.posted
    )


def test_a_dry_run_of_a_started_task_finishes_nothing(world: World, monkeypatch: pytest.MonkeyPatch) -> None:
    world.ready()
    real = stamps.append_many
    calls = {"n": 0}

    def broken(*args: object, **kwargs: object) -> list[stamps.Stamp]:
        calls["n"] += 1
        if calls["n"] == 1:
            raise stamps.StampError("disk full")
        return real(*args, **kwargs)  # type: ignore[arg-type]

    monkeypatch.setattr(stamps, "append_many", broken)
    with pytest.raises(stamps.StampError):
        world.run()
    world.output.clear()
    # The unit has no stamps and no progress comment yet; a dry run says so and does neither.
    assert world.run(dry_run=True) == 0
    assert not (world.scratch / TASK / "stamps").exists() and not world.posted
    assert world.record().progress_posted is False
    said = world.said()
    assert "dry run" in said and "assigned" in said and "claimed" in said and "/progress claimed" in said
    assert calls["n"] == 1
    assert world.run() == 0 and [s.step for s in world.log().stamps] == ["assigned", "claimed"]
    assert world.posted == [(10, "/progress claimed")]


def test_a_dry_run_of_a_complete_unit_has_nothing_to_do(world: World) -> None:
    world.ready()
    assert world.run() == 0
    posted = len(world.posted)
    world.output.clear()
    assert world.run(dry_run=True) == 0
    assert "nothing to do" in world.said() and len(world.posted) == posted and len(world.log().stamps) == 2


def plant_bad_log(world: World, task: str = TASK) -> None:
    """A stamp log that cannot be trusted: a line that is not a stamp."""
    folder = world.scratch / task / "stamps"
    folder.mkdir(parents=True)
    (folder / "0001.jsonl").write_text("not a stamp\n", encoding="utf-8")


@pytest.mark.parametrize("dry_run", [False, True])
def test_a_log_that_cannot_be_trusted_stops_the_start_before_anything_is_made(world: World, dry_run: bool) -> None:
    world.ready()
    plant_bad_log(world)
    assert world.run(dry_run=dry_run) == 1
    assert "the stamp log cannot be used" in world.said() and "not valid JSON" in world.said()
    assert not_made(world)


def test_the_log_of_another_task_stops_the_start(world: World) -> None:
    world.ready()
    plant_unit(world, "30-other")
    shutil.copytree(world.scratch / "30-other" / "stamps", world.scratch / TASK / "stamps")
    assert world.run() == 1 and "the stamp log cannot be used" in world.said() and "30-other" in world.said()
    assert not_made(world)


def test_a_rerun_with_a_damaged_log_is_refused_not_raised(world: World) -> None:
    world.ready()
    assert world.run() == 0
    segment = world.scratch / TASK / "stamps" / "0001.jsonl"
    segment.write_text(segment.read_text(encoding="utf-8").replace('"seq":1', '"seq":9'), encoding="utf-8")
    world.output.clear()
    assert world.run() == 1 and "the stamp log cannot be used" in world.said()


def test_a_fix_whose_parents_log_is_damaged_is_refused_not_raised(world: World) -> None:
    started_parent(world)
    fix_file(world)
    segment = world.scratch / TASK / "stamps" / "0001.jsonl"
    segment.write_text(segment.read_text(encoding="utf-8").replace('"seq":1', '"seq":9'), encoding="utf-8")
    assert world.run(FIX) == 1 and "the stamp log cannot be used" in world.said()
    assert not (world.scratch / FIX / "unit.json").exists()


def test_the_worktree_goes_where_the_workspace_rule_says(world: World) -> None:
    workspace = replace(world.conventions.workspace, worktrees="../../trees/<branch>/")
    world.conventions = replace(world.conventions, workspace=workspace)
    world.ready()
    assert world.run() == 0
    assert (world.ws / "trees" / TASK / "README.md").is_file() and not world.worktree().exists()
    assert world.record().worktree.resolve() == (world.ws / "trees" / TASK).resolve()


def test_a_start_the_hook_did_not_vouch_for_warns_that_the_stamps_will_say_so(world: World) -> None:
    world.ready()
    env = world.env()
    env.who = lambda: {
        "kind": "tool",
        "tool": "coney-tools task start",
        "agent": {"id": "unknown", "type": "unknown", "model": "unknown"},
        "source": "unverified",
    }
    assert start_task(StartRequest(task=TASK), env) == 0
    assert "warning" in world.said() and "unverified" in world.said() and "coney-agent" in world.said()
    assert world.log().stamps[0].who["source"] == "unverified"


def test_a_vouched_start_has_no_such_warning(world: World) -> None:
    world.ready()
    assert world.run() == 0
    assert "unverified" not in world.said()


def test_a_claim_made_without_a_task_id_says_so(world: World) -> None:
    plant_claim(world.github, 10, USER, task=None)
    world.task_file()
    assert world.run() == 1
    assert "has no task id" in world.said() and "None" not in world.said() and untouched(world)


# --- slots ----------------------------------------------------------------------------------------------------------


def plant_unit(
    world: World,
    task: str,
    kind: str = "feature",
    end: str | None = None,
    tree: bool = True,
    workflow: bool = False,
    studio: bool = False,
    networking: bool = False,
    renderer: bool = False,
) -> None:
    """Another unit of this machine on the issue its name starts with: a record, a worktree folder and a log that ends
    at `end` (reviewed, finished); with `workflow`, `studio`, `networking` or `renderer`, its issue carries that label
    (on its claim card)."""
    folder = world.scratch / task
    issue = int(task.split("-", 1)[0])
    if workflow or studio or networking or renderer:
        world.claim(issue, task, exempt=workflow, studio=studio, networking=networking, renderer=renderer)
    tree_path = world.worktree(task)
    if tree:
        tree_path.mkdir(parents=True)
    write_record(
        folder / "unit.json",
        UnitRecord(task, kind, (issue,), USER, task, tree_path, "origin/main", "b" * 40, world.clock.now()),
    )
    steps = ["assigned", "claimed", *([end] if end else [])]
    for step in steps:
        stamps.append(
            folder / "stamps",
            rules=RULES,
            task=task,
            step=step,
            subject="",
            result="pass",
            commit="b" * 40,
            covers={},
            detail={},
            who=WHO,
            clock=world.clock.now,
        )


def test_the_slots_in_use_are_reported(world: World) -> None:
    plant_unit(world, "30-a")
    plant_unit(world, "31-b")
    world.ready()
    assert world.run() == 0
    assert "slots: 3 of 4 places on this machine in use" in world.said()


def with_enforce(world: World, enforce: bool) -> None:
    """Set `tasks.start.slots.enforce` for the world."""
    start = replace(world.conventions.tasks.start, slots=replace(world.conventions.tasks.start.slots, enforce=enforce))
    world.conventions = replace(world.conventions, tasks=replace(world.conventions.tasks, start=start))


def test_over_the_slot_limit_is_only_reported_when_it_is_not_enforced(world: World) -> None:
    with_enforce(world, False)
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready()
    assert world.run() == 0
    assert "slots: 4 of 4 places on this machine in use" in world.said() and "not enforced" in world.said()


def test_over_the_slot_limit_is_refused_while_it_is_enforced(world: World) -> None:
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready()
    assert world.run() == 1
    said = world.said()
    assert "no place for a reimplementation unit (3 of 4 in use, 1 kept for fix)" in said
    assert "tasks.start.slots" in said and untouched(world)
    assert "30-x" in world.said()


def test_a_workflow_task_holds_no_slot_and_is_never_refused(world: World) -> None:
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(kind="tooling", workflow=True)
    assert world.run() == 0
    assert "holds no place" in world.said()


def test_tooling_that_is_not_the_workflow_is_counted_and_refused_like_any_task(world: World) -> None:
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(kind="tooling")
    assert world.run() == 1
    assert "no place for a reimplementation unit (3 of 4 in use, 1 kept for fix)" in world.said()


def test_a_unit_of_a_workflow_task_is_not_counted(world: World) -> None:
    plant_unit(world, "30-a")
    plant_unit(world, "31-b")
    plant_unit(world, "32-flow", kind="tooling", workflow=True)
    world.ready()
    assert world.run() == 0
    assert "slots: 3 of 4 places on this machine in use" in world.said()


def test_a_workflow_label_added_after_task_create_exempts_the_start(world: World) -> None:
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(kind="tooling")
    assert world.run() == 1
    world.claim(10, TASK, exempt=True)  # the label was added; the claim Action's next pass updates the card
    assert world.run() == 0 and "holds no place" in world.said()


def test_a_workflow_label_removed_after_task_create_ends_the_exemption(world: World) -> None:
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(kind="tooling", workflow=True)
    world.claim(10, TASK, exempt=False)  # the label was removed
    assert world.run() == 1 and "no place for a reimplementation unit (3 of 4 in use, 1 kept for fix)" in world.said()


def test_a_task_file_that_says_workflow_does_not_exempt_the_start(world: World) -> None:
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(kind="tooling")
    path = world.scratch / TASK / world.conventions.tasks.file
    text = path.read_text(encoding="utf-8").replace("\n---\n# Task", "\nworkflow: true\n---\n# Task", 1)
    path.write_text(text, encoding="utf-8")
    assert "workflow: true" in path.read_text(encoding="utf-8")
    assert world.run() == 1


def test_a_studio_start_is_admitted_past_three_reimplementation_units(world: World) -> None:
    world.build_slots = 5  # 10 places
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(kind="tooling", studio=True)
    assert world.run() == 0
    assert "slots: 4 of 10 places on this machine in use with 10-fix-the-fight-goal (studio track)" in world.said()


def test_studio_may_not_take_the_place_kept_for_reimplementation(world: World) -> None:
    plant_unit(world, "30-s", kind="tooling", studio=True)
    plant_unit(world, "31-s", kind="tooling", studio=True)
    world.ready(kind="tooling", studio=True)
    assert world.run() == 1
    said = world.said()
    assert "no place for a studio unit (2 of 4 in use, 1 kept for reimplementation, 1 kept for fix)" in said
    assert "30-s" in said and "[studio]" in said and untouched(world)


def test_a_networking_start_is_admitted_past_three_reimplementation_units(world: World) -> None:
    world.conventions = with_networking_place(world.conventions, CONVENTIONS.tasks.start.slots.tracks.networking.min)
    world.build_slots = 5  # 10 places
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(networking=True)
    assert world.run() == 0
    assert (
        "slots: 4 of 10 places on this machine in use with 10-fix-the-fight-goal (networking track, 1 of 1)"
        in world.said()
    )


def test_a_second_networking_unit_is_refused_by_task_start(world: World) -> None:
    world.build_slots = 5
    plant_unit(world, "40-net", networking=True)
    world.ready(networking=True)
    assert world.run() == 1 and "the networking track is full (1 of 1)" in world.said() and untouched(world)


def test_a_renderer_start_is_admitted_past_three_reimplementation_units(world: World) -> None:
    world.conventions = with_renderer_place(world.conventions, CONVENTIONS.tasks.start.slots.tracks.renderer.min)
    world.build_slots = 5  # 10 places
    for number in range(30, 33):
        plant_unit(world, f"{number}-x")
    world.ready(renderer=True)
    assert world.run() == 0
    assert (
        "slots: 4 of 10 places on this machine in use with 10-fix-the-fight-goal (renderer track, 1 of 1)"
        in world.said()
    )


def test_a_second_renderer_unit_is_refused_by_task_start(world: World) -> None:
    world.build_slots = 5
    plant_unit(world, "40-gpu", renderer=True)
    world.ready(renderer=True)
    assert world.run() == 1 and "the renderer track is full (1 of 1)" in world.said() and untouched(world)


def test_a_second_fix_unit_is_refused_by_task_start(world: World) -> None:
    world.build_slots = 5
    plant_unit(world, "40-fix", kind="fix")
    started_parent(world)
    fix_file(world)
    assert world.run(FIX) == 1 and "the fix track is full (1 of 1)" in world.said()


def test_a_unit_that_passed_review_finished_or_lost_its_worktree_holds_no_slot(world: World) -> None:
    plant_unit(world, "30-reviewed", end="reviewed")
    plant_unit(world, "31-finished", end="finished")
    plant_unit(world, "32-gone", tree=False)
    plant_unit(world, "33-working")
    world.ready()
    assert world.run() == 0
    assert "slots: 2 of 4 places on this machine in use" in world.said()


def test_a_unit_with_a_damaged_log_keeps_its_slot(world: World) -> None:
    plant_unit(world, "30-odd")
    segment = world.scratch / "30-odd" / "stamps" / "0001.jsonl"
    segment.write_text(segment.read_text(encoding="utf-8").replace('"seq":1', '"seq":9'), encoding="utf-8")
    world.ready()
    assert world.run() == 0 and "slots: 2 of 4 places on this machine in use" in world.said()


def test_a_folder_that_is_not_a_unit_is_ignored(world: World) -> None:
    (world.scratch / "pcsx2").mkdir(parents=True)
    (world.scratch / "30-odd").mkdir()
    world.ready()
    assert world.run() == 0 and "slots: 1 of 4 places on this machine in use" in world.said()


def test_a_unit_record_that_cannot_be_read_keeps_its_slot(world: World) -> None:
    (world.scratch / "30-odd").mkdir(parents=True)
    (world.scratch / "30-odd" / "unit.json").write_text("{", encoding="utf-8")
    world.ready()
    assert world.run() == 0 and "slots: 2 of 4 places on this machine in use" in world.said()


# --- a fix task -----------------------------------------------------------------------------------------------------
FIX = "10-fix"


def started_parent(world: World, released: bool = True) -> None:
    """The ordinary task started and, when `released`, with a `pr-opened` stamp in its log."""
    world.ready()
    assert world.run() == 0
    if released:
        stamps.append(
            world.scratch / TASK / "stamps",
            rules=RULES,
            task=TASK,
            step="pr-opened",
            subject="",
            result="pass",
            commit=git(world.worktree(), "rev-parse", "HEAD").strip(),
            covers={},
            detail={},
            who=WHO,
            clock=world.clock.now,
        )
    world.output.clear()
    world.posted.clear()


def fix_file(world: World, **changes: object) -> None:
    """The task file `task create --fix-of 10` wrote."""
    values: dict[str, object] = {"kind": "fix", "parent": TASK}
    values.update(changes)
    world.task_file(FIX, **values)


def test_a_fix_task_works_in_its_parents_unit_and_log(world: World) -> None:
    started_parent(world)
    fix_file(world)
    branches = world.branches()
    assert world.run(FIX) == 0
    # No new branch or worktree: the fix has a record that points at the parent's.
    assert world.branches() == branches and not world.worktree(FIX).exists()
    record = world.record(FIX)
    parent = world.record(TASK)
    assert (record.kind, record.parent, record.branch, record.worktree) == ("fix", TASK, TASK, parent.worktree)
    assert record.log_task == TASK and record.base_commit == parent.base_commit
    # Its claimed stamp joins the parent's log and says which fix it is.
    report = world.log(TASK)
    assert [s.step for s in report.stamps] == ["assigned", "claimed", "pr-opened", "claimed"]
    assert report.stamps[-1].detail == {"branch": TASK, "base_ref": "origin/main", "kind": "fix", "fix": FIX}
    assert report.stamps[-1].commit == git(world.worktree(), "rev-parse", "HEAD").strip()
    assert not (world.scratch / FIX / "stamps").exists()
    assert world.posted == []  # `task create --fix-of` posted /progress fix; the claim is not new


def test_a_fix_needs_the_claim_of_the_task_it_fixes(world: World) -> None:
    started_parent(world)
    fix_file(world, parent="10-another-name")
    assert world.run(FIX) == 1 and "was made for the task '10-fix-the-fight-goal'" in world.said()
    assert not (world.scratch / FIX / "unit.json").exists()


def test_a_fix_of_a_task_that_has_no_unit_is_refused(world: World) -> None:
    started_parent(world)
    fix_file(world, parent="10-another-name")
    world.github.comment_list[10].clear()
    world.claim(task="10-another-name")
    assert world.run(FIX) == 1 and "no unit of task '10-another-name'" in world.said()


def test_a_fix_of_a_unit_that_was_never_started_is_refused(world: World) -> None:
    world.claim()
    fix_file(world)
    assert world.run(FIX) == 1 and f"no unit of task '{TASK}'" in world.said() and "task start" in world.said()


def test_a_fix_of_a_unit_never_released_is_refused(world: World) -> None:
    started_parent(world, released=False)
    fix_file(world)
    assert world.run(FIX) == 1 and "never released" in world.said() and "pr-opened" in world.said()
    assert not (world.scratch / FIX / "unit.json").exists()


def test_a_fix_whose_worktree_is_gone_is_refused(world: World) -> None:
    started_parent(world)
    fix_file(world)
    git(world.main, "worktree", "remove", "--force", str(world.worktree()))
    assert world.run(FIX) == 1 and "worktree is gone" in world.said()


def test_a_fix_task_file_without_a_parent_is_refused(world: World) -> None:
    started_parent(world)
    fix_file(world, parent="")
    assert world.run(FIX) == 1 and "names no parent" in world.said() and "task create --fix-of" in world.said()


def test_a_fix_reuses_the_claim_so_the_limit_does_not_apply(world: World) -> None:
    started_parent(world)
    fix_file(world)
    for number in range(20, 20 + CONVENTIONS.claims.limits.maintainer):
        world.claim(number, f"task-{number}")  # with the parent's, one open claim more than a maintainer may hold
    assert world.run(FIX) == 0


def test_fix_slots_are_counted_apart_from_task_slots(world: World) -> None:
    with_enforce(world, False)
    plant_unit(world, "40-fix", kind="fix")
    started_parent(world)
    fix_file(world)
    assert world.run(FIX) == 0
    assert "(fix track, 2 of 1)" in world.said() and "not enforced" in world.said()
    assert "reimplementation track" not in world.said()


def test_a_fix_is_over_when_a_review_passes_after_it_started(world: World) -> None:
    started_parent(world)
    fix_file(world)
    assert world.run(FIX) == 0
    held = task_slots.scan(world.scratch, world.conventions, world.clock.now())
    assert [holder.task for holder in held.held("fix")] == [FIX]
    stamps.append(
        world.scratch / TASK / "stamps",
        rules=RULES,
        task=TASK,
        step="reviewed",
        subject="",
        result="pass",
        commit=git(world.worktree(), "rev-parse", "HEAD").strip(),
        covers={},
        detail={},
        who=WHO,
        clock=world.clock.now,
    )
    held = task_slots.scan(world.scratch, world.conventions, world.clock.now())
    # The parent has passed review too, so neither unit holds a slot.
    assert held.holders == ()


# --- the command line -----------------------------------------------------------------------------------------------
def parse(*words: str) -> argparse.Namespace:
    """Parse a `task` command line."""
    group = argparse.ArgumentParser().add_subparsers(dest="group")
    task_cli.add_task_parser(group)
    return group.choices["task"].parse_args(words)


def test_the_start_arguments() -> None:
    args = parse("start", "10-fix")
    assert (args.command, args.task, args.base, args.remote, args.no_fetch, args.dry_run) == (
        "start",
        "10-fix",
        None,
        "origin",
        False,
        False,
    )
    args = parse("start", "--base", "release", "--remote", "up", "--no-fetch", "--dry-run")
    assert (args.task, args.base, args.remote, args.no_fetch, args.dry_run) == (None, "release", "up", True, True)


def test_start_from_the_command_line_uses_the_checkout_it_runs_in(
    world: World, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    world.ready()
    monkeypatch.chdir(world.main)
    status = task_cli.run_task(parse("start", TASK), remote=world.github, now=world.clock.now)
    assert status == 0 and world.worktree().is_dir()
    assert "started" in capsys.readouterr().out
    # The report names the one place to continue: the worktree.
    assert unit.task_name(world.worktree()) == TASK


def test_start_without_a_task_name_uses_coney_task_then_says_what_is_missing(
    world: World, monkeypatch: pytest.MonkeyPatch
) -> None:
    world.ready()
    monkeypatch.chdir(world.main)
    monkeypatch.setenv("CONEY_TASK", TASK)
    assert task_cli.run_task(parse("start"), remote=world.github, now=world.clock.now) == 0
    monkeypatch.delenv("CONEY_TASK")
    with pytest.raises(ConfigError, match="name the task"):
        task_cli.run_task(parse("start"), remote=world.github, now=world.clock.now)


def test_the_json_of_a_record_has_no_game_data_and_no_backslashes(world: World) -> None:
    world.ready()
    assert world.run() == 0
    text = (world.scratch / TASK / "unit.json").read_text(encoding="utf-8")
    assert "\\" not in text and parse_time(json.loads(text)["started"]) == world.clock.now()


# --- adopting a branch made before units existed --------------------------------------------------------------------
def made_by_hand(world: World, task: str = TASK, with_worktree: bool = True, commits: int = 2) -> Path:
    """A branch `task` with `commits` commits and (by default) a worktree at the workspace's place, made with plain git,
    as the branches of pull requests were before `task start`; returns the worktree's path."""
    tree = world.worktree(task)
    tree.parent.mkdir(parents=True, exist_ok=True)
    git(world.main, "worktree", "add", "-q", "-b", task, str(tree), "main")
    for number in range(commits):
        (tree / f"work{number}.txt").write_text(f"{number}" + chr(10), encoding="utf-8")
        git(tree, "add", "-A")
        git(tree, "commit", "-q", "-m", f"work {number}")
    if not with_worktree:
        git(world.main, "worktree", "remove", "--force", str(tree))
    return tree


def test_a_start_without_adopt_refuses_a_branch_that_exists_and_says_how_to_take_it_over(world: World) -> None:
    world.ready()
    made_by_hand(world)
    assert world.run() == 1
    assert f"branch '{TASK}' exists already" in world.said() and "--adopt" in world.said()
    assert not world.posted


def test_adopt_makes_a_unit_of_the_branch_and_worktree_with_the_branch_name_kept(world: World) -> None:
    world.ready()
    tree = made_by_hand(world)
    tip = git(tree, "rev-parse", "HEAD").strip()
    assert world.run(adopt=True) == 0
    record = world.record()
    assert record.branch == TASK and record.worktree.resolve() == tree.resolve() and record.task == TASK
    assert record.base_ref == "origin/main" and record.base_commit == git(world.main, "rev-parse", "main").strip()
    assert (
        git(tree, "rev-parse", "HEAD").strip() == tip and git(tree, "rev-parse", "--abbrev-ref", "HEAD").strip() == TASK
    )
    assert world.branches().count(TASK) == 1
    assert [s.step for s in world.log().stamps] == ["assigned", "claimed"]
    claimed = world.log().latest("claimed")
    assert claimed is not None and claimed.detail["adopted"] is True and claimed.commit == tip
    assert (10, "/progress claimed") in world.posted and "adopted" in world.said()


def test_adopt_makes_the_worktree_of_a_branch_that_has_none(world: World) -> None:
    world.ready()
    made_by_hand(world, with_worktree=False)
    assert not world.worktree().exists()
    assert world.run(adopt=True) == 0
    assert world.worktree().is_dir() and git(world.worktree(), "rev-parse", "--abbrev-ref", "HEAD").strip() == TASK
    assert (world.worktree() / "work1.txt").is_file()


def test_adopt_starts_from_where_the_branch_left_main_not_from_main_now(world: World) -> None:
    world.ready()
    made_by_hand(world)
    left = git(world.main, "rev-parse", "main").strip()
    world.push_to_origin()
    assert world.run(adopt=True) == 0
    assert world.record().base_commit == left


def test_adopt_needs_the_branch(world: World) -> None:
    world.ready()
    assert world.run(adopt=True) == 1
    assert f"no branch '{TASK}' to adopt" in world.said() and untouched(world)


def test_adopt_is_not_for_a_fix_task(world: World) -> None:
    world.ready(kind="fix", parent=TASK)
    made_by_hand(world)
    assert world.run(adopt=True) == 1 and "ordinary task" in world.said()


def test_adopt_refuses_a_branch_checked_out_in_the_main_checkout(world: World) -> None:
    world.ready()
    made_by_hand(world, with_worktree=False)
    git(world.main, "checkout", "-q", TASK)
    assert world.run(adopt=True) == 1 and "checked out in the main checkout" in world.said()
    git(world.main, "checkout", "-q", "main")


def test_adopt_keeps_the_claim_checks(world: World) -> None:
    world.ready()
    made_by_hand(world)
    world.github.items[10].view = replace(world.github.view(10), state="closed")
    assert world.run(adopt=True) == 1 and "#10 is closed" in world.said()


def test_an_adopted_unit_is_counted_in_its_track_like_any_started_unit(world: World) -> None:
    world.ready()
    made_by_hand(world)
    assert world.run(adopt=True) == 0
    assert [h.task for h in task_slots.scan(world.scratch, world.conventions, world.clock.now()).holders] == [TASK]


def test_a_dry_run_of_an_adoption_changes_nothing(world: World) -> None:
    world.ready()
    made_by_hand(world)
    before = git(world.main, "worktree", "list")
    assert world.run(adopt=True, dry_run=True) == 0
    assert "would adopt the branch" in world.said() and not world.posted
    assert not (world.scratch / TASK / "unit.json").exists() and git(world.main, "worktree", "list") == before


def test_a_rerun_of_an_adopted_start_changes_nothing(world: World) -> None:
    world.ready()
    made_by_hand(world)
    assert world.run(adopt=True) == 0
    world.output.clear()
    assert world.run(adopt=True) == 0 and "already started" in world.said()
    assert len(world.log().stamps) == 2


def test_the_command_line_has_adopt() -> None:
    assert parse("start", "10-fix").adopt is False
    assert parse("start", "10-fix", "--adopt").adopt is True


def test_task_start_follows_a_lapsed_kept_place(world: World) -> None:
    # Issue 1370: the guard and `task start` read the fill check's record of the places that lapsed.
    # Two game units and a fix leave one place, the one kept for networking; the fix place never lapses.
    world.conventions = with_networking_place(world.conventions, CONVENTIONS.tasks.start.slots.tracks.networking.min)
    plant_unit(world, "30-x")
    plant_unit(world, "31-x")
    plant_unit(world, "32-x", kind="fix")
    world.ready()
    assert world.run() == 1 and "1 kept for networking" in world.said()
    world.output.clear()
    task_slots.write_lapses(world.scratch, world.clock.now(), {"networking": "no networking task or issue can start"})
    assert world.run() == 0
    assert "slots: 4 of 4 places on this machine in use" in world.said()
