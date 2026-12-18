// SPDX-FileCopyrightText: 2026 Thomas Christoffel
// SPDX-License-Identifier: Apache-2.0
import { mount, registerPage } from "../../espos/ui/src/mount";
import { HardwarePage } from "./pages/hardware";

registerPage({ path: "/hardware", title: "Hardware", page: HardwarePage, order: 15 });
mount();
