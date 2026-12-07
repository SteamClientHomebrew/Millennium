import { PluginComponent } from '../types';

export interface DependencySpec {
	name: string;
	range?: string;
}

export const ParseDependencySpec = (spec: string): DependencySpec => {
	const atIndex = spec.indexOf('@');
	return atIndex === -1 ? { name: spec } : { name: spec.slice(0, atIndex), range: spec.slice(atIndex + 1) };
};

interface ParsedVersion {
	core: number[];
	preRelease: string[];
}

const ParseVersion = (version: string): ParsedVersion | undefined => {
	const match = /^[vV]?(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?(?:\+.*)?$/.exec(version.trim());
	if (!match) return undefined;

	return { core: [Number(match[1]), Number(match[2]), Number(match[3])], preRelease: match[4] ? match[4].split('.') : [] };
};

const ComparePreRelease = (left: string[], right: string[]): number => {
	if (!left.length || !right.length) return left.length === right.length ? 0 : left.length ? -1 : 1;

	for (let i = 0; i < Math.max(left.length, right.length); i++) {
		if (left[i] === undefined) return -1;
		if (right[i] === undefined) return 1;
		if (left[i] === right[i]) continue;

		const leftNumeric = /^\d+$/.test(left[i]);
		const rightNumeric = /^\d+$/.test(right[i]);

		if (leftNumeric && rightNumeric) return Number(left[i]) < Number(right[i]) ? -1 : 1;
		if (leftNumeric !== rightNumeric) return leftNumeric ? -1 : 1;
		return left[i] < right[i] ? -1 : 1;
	}
	return 0;
};

const CompareVersions = (left: ParsedVersion, right: ParsedVersion): number => {
	for (let i = 0; i < 3; i++) {
		if (left.core[i] !== right.core[i]) return left.core[i] < right.core[i] ? -1 : 1;
	}
	return ComparePreRelease(left.preRelease, right.preRelease);
};

/** Mirrors semver::satisfies in the backend: >=, <=, >, <, = (or bare) and lenient on unparseable input. */
export const SatisfiesRange = (version: string, range: string): boolean => {
	const operator = ['>=', '<=', '>', '<', '='].find((candidate) => range.startsWith(candidate)) ?? '=';
	const installed = ParseVersion(version);
	const target = ParseVersion(operator === '=' && !range.startsWith('=') ? range : range.slice(operator.length));

	if (!installed || !target) return true;

	const result = CompareVersions(installed, target);

	switch (operator) {
		case '>=':
			return result >= 0;
		case '<=':
			return result <= 0;
		case '>':
			return result > 0;
		case '<':
			return result < 0;
		default:
			return result === 0;
	}
};

/** A requirement is met by a plugin that is enabled, not crashed and inside the requested version range. */
export const IsRequirementMet = (spec: string, plugins: PluginComponent[]): boolean => {
	const { name, range } = ParseDependencySpec(spec);
	const plugin = plugins?.find((installed) => installed?.data?.name === name);

	if (!plugin?.enabled || plugin.status === 'crashed') return false;
	return !range || SatisfiesRange(plugin.data.version ?? '', range);
};

export const GetUnmetRequirements = (specs: string[] | undefined, plugins: PluginComponent[]): string[] =>
	(Array.isArray(specs) ? specs : []).filter((spec) => !IsRequirementMet(spec, plugins)).map((spec) => ParseDependencySpec(spec).name);
