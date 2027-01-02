"""Bounded coordinate search shared by the Vulkan runner and its unit tests."""

from dataclasses import dataclass
import math


@dataclass(frozen=True)
class Axis:
    name: str
    low: float
    high: float
    step: float
    resolution: float

    def __post_init__(self):
        values = (self.low, self.high, self.step, self.resolution)
        if not all(map(math.isfinite, values)) or not (
            self.low < self.high and 1e-8 <= self.resolution <= self.step <= self.high - self.low
            and self.resolution >= math.ulp(max(abs(self.low), abs(self.high)))
        ):
            raise ValueError(f"범위 또는 간격 오류: {self.name}")


def search(axes, best, observation, *, evaluate, restore, reached, budget, patience,
           phase, record, fill=False):
    """Count patience in complete sweeps. An evaluation always captures a fresh image."""
    steps = {axis.name: axis.step for axis in axes}
    idle = 0
    count = 0
    goal = reached(observation)
    while count < budget and (not goal or (fill and phase != "camera")) and (fill or idle < patience):
        improved = False
        for axis in axes:
            value = best[axis.name]
            step = steps[axis.name]
            for direction in (1, -1):
                trial_value = round(min(axis.high, max(axis.low, value + direction * step)), 9)
                if trial_value == value:
                    continue
                trial = {**best, axis.name: trial_value}
                try:
                    current = evaluate(trial, phase)
                    accepted = current[phase]["score"] > observation[phase]["score"] + 1e-7
                    record(current, trial, accepted, phase)
                except BaseException:
                    restore(best)
                    raise
                count += 1
                if accepted:
                    best, observation = trial, current
                    improved = True
                    goal = reached(observation)
                else:
                    restore(best)
                if accepted or count == budget:
                    break
            if count == budget or (goal and (not fill or phase == "camera")):
                break
        if improved:
            idle = 0
        else:
            idle += 1
            steps = {axis.name: max(axis.resolution, steps[axis.name] / 2) for axis in axes}
    reason = "goal" if goal else "patience" if idle >= patience else "budget"
    return best, observation, count, idle, reason
