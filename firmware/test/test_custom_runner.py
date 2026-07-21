"""PlatformIO adapter for the tiny project-owned C++ test registry."""

from __future__ import annotations

import re

import click
from platformio.public import TestCase, TestRunnerBase, TestStatus


_RESULT = re.compile(r"^\[\s*(OK|FAILED)\s*\]\s+(.+?)\s*$")


class CustomTestRunner(TestRunnerBase):
    """Build the native executable and map its explicit result lines."""

    def on_testing_line_output(self, line: str) -> None:
        click.echo(line, nl=False)
        match = _RESULT.match(line.strip())
        if not match:
            return
        status = (
            TestStatus.PASSED
            if match.group(1) == "OK"
            else TestStatus.FAILED
        )
        self.test_suite.add_case(
            TestCase(name=match.group(2), status=status)
        )

    def stage_testing(self):
        result = super().stage_testing()
        if not self.test_suite.cases:
            self.test_suite.add_case(
                TestCase(
                    name="native_test_registry_executed",
                    status=TestStatus.FAILED,
                    message="test executable reported no project test cases",
                )
            )
        return result
