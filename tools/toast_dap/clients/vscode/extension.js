/**
 * @file extension.js
 * @author Xein
 * @date 24 Dec 2026
 * @brief Tells VS Code where toast-dap is; everything else is in package.json
 */

const vscode = require("vscode");
const path = require("path");

exports.activate = (context) => {
	const factory = {
		createDebugAdapterDescriptor() {
			const sdk = vscode.workspace.getConfiguration("toast").get("sdk") || process.env.TOAST_SDK;
			if (!sdk) {
				throw new Error("Set toast.sdk, or pick an SDK in the Toast Editor and restart VS Code");
			}
			const name = process.platform === "win32" ? "toast-dap.exe" : "toast-dap";
			return new vscode.DebugAdapterExecutable(path.join(sdk, name));
		},
	};
	context.subscriptions.push(vscode.debug.registerDebugAdapterDescriptorFactory("toast", factory));
};
