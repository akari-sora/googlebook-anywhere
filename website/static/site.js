// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// The copy buttons of the code blocks: hidden in the page, because without this script they would do nothing.
for (const button of document.querySelectorAll(".copy")) {
	button.hidden = false;
	const label = button.textContent;
	button.addEventListener("click", async () => {
		await navigator.clipboard.writeText(button.parentElement.querySelector("code").textContent);
		button.textContent = button.dataset.done;
		setTimeout(() => { button.textContent = label; }, 1500);
	});
}
