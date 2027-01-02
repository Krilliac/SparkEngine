'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const contract = require('./trusted-ci-aggregate-status.js');

const SHA = 'a'.repeat(40);
const CONTEXT = 'Trusted Exact-Source CI / Aggregate';
const REPORTER_CONTEXTS = [
    'Build Matrix Verifier / Exact Source',
    'CodeQL Trusted / Exact Source'
];
const REPOSITORY = 'Krilliac/SparkEngine';
const REPOSITORY_ID = 1026738544;
const SERVER_URL = 'https://github.com';
const OWN_TARGET = 'https://github.com/Krilliac/SparkEngine/actions/runs/100/attempts/1';
const REPORTER_TARGET = 'https://github.com/Krilliac/SparkEngine/actions/runs/200/attempts/2';
const DESCRIPTION = `Trusted exact-source aggregate is awaiting both reporters for ${SHA.slice(0, 12)}.`;

function creator() {
    return { login: 'github-actions[bot]', id: 41898282 };
}

function createdStatus() {
    return {
        id: 700,
        state: 'pending',
        context: CONTEXT,
        target_url: OWN_TARGET,
        creator: creator()
        // GitHub's create-status response intentionally has no `sha` field.
    };
}

function inventories() {
    return {
        combined: {
            sha: SHA,
            total_count: 2,
            statuses: [
                {
                    id: 701,
                    state: 'pending',
                    context: CONTEXT,
                    target_url: REPORTER_TARGET,
                    description: DESCRIPTION
                    // Combined-status entries intentionally have no creator or sha.
                },
                {
                    id: 702,
                    state: 'success',
                    context: 'CodeQL Trusted / Exact Source',
                    target_url: REPORTER_TARGET,
                    description: 'Trusted CodeQL verified.'
                }
            ]
        },
        listed: [
            {
                id: 701,
                state: 'pending',
                context: CONTEXT,
                target_url: REPORTER_TARGET,
                description: DESCRIPTION,
                creator: creator()
            },
            {
                id: 702,
                state: 'success',
                context: 'CodeQL Trusted / Exact Source',
                target_url: REPORTER_TARGET,
                description: 'Trusted CodeQL verified.',
                creator: creator()
            },
            {
                id: 699,
                state: 'pending',
                context: CONTEXT,
                target_url: OWN_TARGET,
                description: `Trusted exact-source aggregate is evaluating ${SHA.slice(0, 12)}.`,
                creator: creator()
            },
            {
                id: 698,
                state: 'failure',
                context: CONTEXT,
                target_url: OWN_TARGET,
                description: `Trusted exact-source evidence is incomplete for ${SHA.slice(0, 12)}.`,
                creator: creator()
            }
        ]
    };
}

const created = createdStatus();
assert.strictEqual(contract.validateCreatedStatus(created, {
    state: 'pending', context: CONTEXT, targetUrl: OWN_TARGET
}), created);

const liveShape = inventories();
assert.strictEqual(contract.validateLatestPendingStatus({
    combined: liveShape.combined,
    listed: liveShape.listed,
    context: CONTEXT,
    targetSha: SHA,
    ownPendingId: 700,
    ownPendingTargetUrl: OWN_TARGET,
    authorizedTargetUrls: [OWN_TARGET, REPORTER_TARGET]
}).id, 701);

assert.strictEqual(contract.hasCurrentPendingLease({
    combined: liveShape.combined,
    listed: liveShape.listed,
    context: CONTEXT,
    targetSha: SHA,
    ownPendingId: 700,
    ownPendingTargetUrl: OWN_TARGET
}), false);

const ownedLease = inventories();
ownedLease.combined.statuses[0] = {
    id: 700,
    state: 'pending',
    context: CONTEXT,
    target_url: OWN_TARGET,
    description: `Trusted exact-source aggregate is evaluating ${SHA.slice(0, 12)}.`
};
ownedLease.listed.unshift({
    ...ownedLease.combined.statuses[0],
    creator: creator()
});
assert.strictEqual(contract.hasCurrentPendingLease({
    combined: ownedLease.combined,
    listed: ownedLease.listed,
    context: CONTEXT,
    targetSha: SHA,
    ownPendingId: 700,
    ownPendingTargetUrl: OWN_TARGET
}), true);

function readinessInventories() {
    const combined = {
        sha: SHA,
        total_count: 3,
        statuses: [
            { id: 710, state: 'pending', context: CONTEXT },
            { id: 711, state: 'success', context: REPORTER_CONTEXTS[0],
                target_url: `${SERVER_URL}/${REPOSITORY}/actions/runs/900/attempts/2` },
            { id: 712, state: 'failure', context: REPORTER_CONTEXTS[1],
                target_url: `${SERVER_URL}/${REPOSITORY}/actions/runs/901/attempts/1` }
        ]
    };
    return {
        combined,
        listed: combined.statuses.map(status => ({ ...status, creator: creator() }))
    };
}

const readiness = readinessInventories();
assert.strictEqual(contract.hasTerminalReporterSet({
    combined: readiness.combined,
    listed: readiness.listed,
    targetSha: SHA,
    contexts: REPORTER_CONTEXTS
}), true);

function completedReporterEvent() {
    return {
        id: 900,
        workflow_id: 349562521,
        run_number: 65,
        run_attempt: 2,
        name: 'Build Matrix Verifier',
        path: '.github/workflows/build-matrix-verifier.yml@refs/heads/Working',
        event: 'workflow_run',
        status: 'completed',
        conclusion: 'success',
        head_branch: 'Working',
        head_sha: SHA,
        repository: { id: REPOSITORY_ID, full_name: REPOSITORY },
        head_repository: { id: REPOSITORY_ID, full_name: REPOSITORY }
    };
}

const exactEventRun = completedReporterEvent();
assert.strictEqual(contract.isExactCompletedReporterEvent({
    combined: readinessInventories().combined,
    targetSha: SHA,
    repository: { id: REPOSITORY_ID, full_name: REPOSITORY },
    serverUrl: SERVER_URL,
    action: 'completed',
    payloadRepository: { id: REPOSITORY_ID, full_name: REPOSITORY },
    workflowRun: exactEventRun,
    currentRun: completedReporterEvent()
}), true);

for (const [label, mutate] of [
    ['stale reporter target', value => { value.workflowRun.id = 899; }],
    ['wrong reporter path', value => { value.workflowRun.path = '.github/workflows/forged.yml'; }],
    ['wrong reporter repository', value => { value.workflowRun.repository.full_name = 'evil/fork'; }],
    ['wrong reporter head repository', value => { value.workflowRun.head_repository.full_name = 'evil/fork'; }],
    ['wrong reporter head branch', value => { value.workflowRun.head_branch = 'Other'; }],
    ['wrong reporter head sha', value => { value.workflowRun.head_sha = 'b'.repeat(40); }],
    ['stale reporter attempt', value => { value.currentRun.run_attempt = 3; }],
    ['wrong workflow id', value => { value.currentRun.workflow_id = 1; }],
    ['nonterminal reporter event', value => { value.action = 'in_progress'; }]
]) {
    const value = {
        combined: readinessInventories().combined,
        targetSha: SHA,
        repository: { id: REPOSITORY_ID, full_name: REPOSITORY },
        serverUrl: SERVER_URL,
        action: 'completed',
        payloadRepository: { id: REPOSITORY_ID, full_name: REPOSITORY },
        workflowRun: completedReporterEvent(),
        currentRun: completedReporterEvent()
    };
    mutate(value);
    assert.strictEqual(contract.isExactCompletedReporterEvent(value), false, label);
}

for (const [label, mutate, expected] of [
    ['reporter pending', value => { value.statuses[1].state = 'pending'; }, false],
    ['reporter missing', value => { value.statuses.splice(1, 1); value.total_count -= 1; }, false],
    ['wrong readiness root sha', value => { value.sha = 'b'.repeat(40); }, 'throw'],
    ['duplicate reporter context', value => { value.statuses.push({ ...value.statuses[1], id: 713 }); value.total_count += 1; }, 'throw'],
    ['unknown reporter state', value => { value.statuses[1].state = 'queued'; }, 'throw']
]) {
    const value = readinessInventories();
    mutate(value.combined);
    value.listed = value.combined.statuses.map(status => ({ ...status, creator: creator() }));
    const evaluate = () => contract.hasTerminalReporterSet({
        combined: value.combined,
        listed: value.listed,
        targetSha: SHA,
        contexts: REPORTER_CONTEXTS
    });
    if (expected === 'throw') {
        assert.throws(evaluate, undefined, label);
    } else {
        assert.strictEqual(evaluate(), expected, label);
    }
}

for (const [label, mutate] of [
    ['missing listed creator', value => { delete value.listed[0].creator; }],
    ['wrong combined root sha', value => { value.combined.sha = 'b'.repeat(40); }],
    ['mismatched inventory id', value => { value.listed[0].id = 999; }],
    ['duplicate combined context', value => { value.combined.statuses.push({ ...value.combined.statuses[0], id: 999 }); value.combined.total_count += 1; }],
    ['unauthorized target', value => { value.combined.statuses[0].target_url = 'https://example.invalid'; }],
    ['terminal state', value => { value.combined.statuses[0].state = 'success'; }],
    ['missing current list status', value => { value.listed.shift(); }],
    ['wrong exact description', value => { value.combined.statuses[0].description = 'forged'; }]
]) {
    const hostile = inventories();
    mutate(hostile);
    assert.throws(() => contract.validateLatestPendingStatus({
        combined: hostile.combined,
        listed: hostile.listed,
        context: CONTEXT,
        targetSha: SHA,
        ownPendingId: 700,
        ownPendingTargetUrl: OWN_TARGET,
        authorizedTargetUrls: [OWN_TARGET, REPORTER_TARGET]
    }), undefined, label);
}

const forgedCreator = createdStatus();
forgedCreator.creator.id = 1;
assert.throws(() => contract.validateCreatedStatus(forgedCreator, {
    state: 'pending', context: CONTEXT, targetUrl: OWN_TARGET
}));

(async () => {
    // Check inventories report a total, unlike commit-status history. Verify
    // every page before either badge publisher can mutate a prior check.
    const checkRecords = Array.from({ length: 1000 }, (_, index) => ({ id: index + 1 }));
    for (const count of [0, 1, 99, 100, 101, 200, 1000]) {
        const calls = [];
        const checks = await contract.loadBoundedCheckRuns({
            listPage: async ({ page, per_page: perPage }) => {
                calls.push({ page, perPage });
                return { data: {
                    total_count: count,
                    check_runs: checkRecords.slice((page - 1) * perPage, Math.min(page * perPage, count))
                } };
            }
        });
        assert.deepStrictEqual(checks, checkRecords.slice(0, count));
        assert.strictEqual(calls.length, Math.max(1, Math.ceil(count / 100)));
        assert.ok(calls.every((call, index) => call.page === index + 1 && call.perPage === 100));
    }

    const checkPage = (total, checks) => ({ data: { total_count: total, check_runs: checks } });
    const fullCheckPage = checkPage(101, checkRecords.slice(0, 100));
    const invalidCheckPages = [
        [fullCheckPage, checkPage(101, [])], // truncated page two
        [fullCheckPage, checkPage(102, checkRecords.slice(100, 102))], // growing inventory
        [fullCheckPage, checkPage(100, [])], // shrinking inventory
        [fullCheckPage, checkPage(101, [{ id: 1 }])], // cross-page duplicate
        [checkPage(2, [{ id: 1 }, { id: 1 }])], // same-page duplicate
        [checkPage(101, checkRecords.slice(0, 99))], // truncated first page
        [checkPage(1, [{ id: 1 }, { id: 2 }])], // exceeds declared total
        [checkPage(1001, checkRecords.slice(0, 100))], // exceeds page bound
        [checkPage(-1, [])],
        [checkPage(1.5, [])],
        [checkPage('1', [{ id: 1 }])],
        [checkPage(1, [null])],
        [checkPage(1, [{ id: 0 }])],
        [checkPage(1, [{ id: Number.MAX_SAFE_INTEGER + 1 }])],
        [checkPage(1, [{ id: '1' }])],
        [checkPage(1, {})],
        [{ data: {} }],
        [null]
    ];
    for (const pages of invalidCheckPages) {
        let updates = 0;
        await assert.rejects(async () => {
            let pageIndex = 0;
            const checks = await contract.loadBoundedCheckRuns({
                listPage: async () => pages[pageIndex++]
            });
            updates += checks.length;
        }, /Check-run inventory/);
        assert.strictEqual(updates, 0);
    }
    for (const options of [
        { listPage: null },
        { pageSize: 0 }, { pageSize: 101 }, { pageSize: 1.5 },
        { maximumPages: 0 }, { maximumPages: 11 }, { maximumPages: 1.5 }
    ]) {
        await assert.rejects(contract.loadBoundedCheckRuns({
            listPage: async () => checkPage(0, []), ...options
        }), /Check-run inventory request is malformed/);
    }

    // Execute the actual workflow scripts with an in-memory API. A late forged
    // check or owning run must prevent updates to earlier authenticated checks.
    const workflow = fs.readFileSync(path.join(__dirname, '../workflows/trusted-ci-aggregate.yml'), 'utf8')
        .replace(/\r\n/g, '\n');
    function workflowScript(stepName) {
        const start = workflow.indexOf(`    - name: ${stepName}\n`);
        assert.ok(start >= 0);
        const next = workflow.indexOf('\n    - name:', start + 1);
        const step = workflow.slice(start, next < 0 ? undefined : next);
        const script = step.indexOf('        script: |\n');
        assert.ok(script >= 0);
        return step.slice(script + '        script: |\n'.length)
            .split('\n').map(line => line.startsWith('          ') ? line.slice(10) : line).join('\n');
    }
    const badgeName = 'Trusted Exact-Source CI Aggregate';
    const badgePrefix = `sparkengine-trusted-ci:${REPOSITORY}:${SHA}:`;
    const detailsPrefix = `${SERVER_URL}/${REPOSITORY}/runs/`;
    const badgeContext = { repo: { owner: 'Krilliac', repo: 'SparkEngine' }, serverUrl: SERVER_URL };
    const repository = { id: REPOSITORY_ID, full_name: REPOSITORY };
    function badgeChecks(count, status) {
        return Array.from({ length: count }, (_, index) => ({
            id: index + 1, name: badgeName, head_sha: SHA,
            external_id: `${badgePrefix}${1000 + index}:1`,
            details_url: `${detailsPrefix}${index + 1}`,
            app: { slug: 'github-actions' }, status,
            conclusion: status === 'completed' ? 'failure' : null
        }));
    }
    function badgeApi(records, badRun = false, missingSecondPage = false) {
        const updates = [];
        const reads = [];
        return { updates, reads, rest: {
            checks: {
                listForRef: async request => {
                    assert.strictEqual(request.check_name, badgeName);
                    assert.strictEqual(request.ref, SHA);
                    assert.strictEqual(request.filter, 'all');
                    assert.strictEqual(request.per_page, 100);
                    reads.push(request.page);
                    return checkPage(records.length,
                        missingSecondPage && request.page === 2 ? [] : records.slice(
                            (request.page - 1) * request.per_page, request.page * request.per_page));
                },
                update: async request => {
                    updates.push(request);
                    return { data: { id: request.check_run_id, status: request.status, conclusion: request.conclusion } };
                }
            },
            repos: { get: async () => ({ data: repository }) },
            actions: { getWorkflowRunAttempt: async request => ({ data: {
                id: request.run_id, run_attempt: request.attempt_number,
                name: 'Trusted Exact-Source CI', path: '.github/workflows/trusted-ci-aggregate.yml',
                status: 'completed', conclusion: 'failure', head_branch: 'Working',
                head_sha: badRun && request.run_id === 1100 ? 'b'.repeat(40) : SHA,
                repository, head_repository: repository
            } }) }
        } };
    }
    const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
    const reaperScript = workflowScript('Reap abandoned exact-source badge checks');
    const reap = new AsyncFunction('github', 'context', 'require', 'process', reaperScript);
    const invokeReaper = api => reap(api, badgeContext, () => contract, { env: { TARGET_SHA: SHA } });
    const finalizerScript = workflowScript('Finalize exact-source badge check');
    const neutralization = finalizerScript.slice(finalizerScript.indexOf("if (conclusion === 'success') {"),
        finalizerScript.indexOf('const finalEvidence = {}')) + '\n}';
    assert.ok(neutralization.includes('github.rest.checks.update'));
    const finalize = new AsyncFunction('github', 'context', 'statusContract', 'name', 'targetSha', 'prefix',
        'detailsPrefix', 'checkId', 'conclusion', neutralization);
    const invokeFinalizer = api => finalize(api, badgeContext, contract, badgeName, SHA, badgePrefix,
        detailsPrefix, 101, 'success');
    for (const [run, status, expectedUpdates] of [
        [invokeReaper, 'in_progress', 101], [invokeFinalizer, 'completed', 100]
    ]) {
        const api = badgeApi(badgeChecks(101, status));
        await run(api);
        assert.deepStrictEqual(api.reads, [1, 2]);
        assert.strictEqual(api.updates.length, expectedUpdates);
        assert.ok(api.updates.every(update => update.conclusion === 'neutral'));
        for (const mutation of ['forged-check', 'missing-page', 'duplicate-id']) {
            const records = badgeChecks(101, status);
            if (mutation === 'forged-check') records[100].app.slug = 'other-app';
            if (mutation === 'duplicate-id') records[100].id = records[0].id;
            const failedApi = badgeApi(records, false, mutation === 'missing-page');
            await assert.rejects(run(failedApi));
            assert.strictEqual(failedApi.updates.length, 0, mutation);
        }
    }
    const badOwningRun = badgeApi(badgeChecks(101, 'in_progress'), true);
    await assert.rejects(invokeReaper(badOwningRun), /exact completed aggregate run/);
    assert.strictEqual(badOwningRun.updates.length, 0);

    // Regression: GitHub's status-history endpoint is newest-first. An exact
    // terminal reporter can fall onto page two after repeated aggregate runs;
    // its authenticated record must still be available to the aggregate.
    const buildReporter = readiness.listed.find(status => status.id === 711);
    const codeqlReporter = readiness.listed.find(status => status.id === 712);
    assert.ok(buildReporter);
    assert.ok(codeqlReporter);
    const firstHistoryPage = Array.from({ length: 100 }, (_, index) => ({
        id: 1000 + index,
        state: 'success',
        context: `historic-${index}`,
        target_url: `https://example.invalid/status/${index}`,
        description: 'historic status',
        creator: creator()
    }));
    firstHistoryPage[0] = buildReporter;
    const historyCalls = [];
    const pagedHistory = await contract.loadBoundedCommitStatusHistory({
        listPage: async ({ page, per_page: perPage }) => {
            historyCalls.push({ page, perPage });
            return { data: page === 1 ? firstHistoryPage : page === 2 ? [codeqlReporter] : [] };
        }
    });
    assert.deepStrictEqual(historyCalls, [
        { page: 1, perPage: 100 },
        { page: 2, perPage: 100 }
    ]);
    assert.strictEqual(pagedHistory.length, 101);
    assert.strictEqual(contract.hasTerminalReporterSet({
        combined: readiness.combined,
        listed: pagedHistory,
        targetSha: SHA,
        contexts: REPORTER_CONTEXTS
    }), true);

    await assert.rejects(
        contract.loadBoundedCommitStatusHistory({
            listPage: async () => ({ data: [] }),
            maximumPages: 11
        }),
        /Commit-status history request is malformed/
    );

    const successfulCalls = [];
    const published = await contract.publishValidatedTerminalStatus({
        createStatus: async request => {
            successfulCalls.push(request);
            return { data: {
                id: 800,
                state: request.state,
                context: request.context,
                target_url: request.target_url,
                creator: creator()
            } };
        },
        request: { owner: 'Krilliac', repo: 'SparkEngine', sha: SHA },
        state: 'success',
        context: CONTEXT,
        targetUrl: OWN_TARGET,
        successDescription: 'passed',
        pendingDescription: 'uncertain'
    });
    assert.strictEqual(published.state, 'success');
    assert.deepStrictEqual(successfulCalls.map(request => request.state), ['success']);

    const failureCalls = [];
    const publishedFailure = await contract.publishValidatedTerminalStatus({
        createStatus: async request => {
            failureCalls.push(request);
            return { data: {
                id: 803,
                state: request.state,
                context: request.context,
                target_url: request.target_url,
                creator: creator()
            } };
        },
        request: { owner: 'Krilliac', repo: 'SparkEngine', sha: SHA },
        state: 'failure',
        context: CONTEXT,
        targetUrl: OWN_TARGET,
        failureDescription: 'failed',
        pendingDescription: 'uncertain'
    });
    assert.strictEqual(publishedFailure.state, 'failure');
    assert.strictEqual(failureCalls[0].description, 'failed');
    assert.deepStrictEqual(failureCalls.map(request => request.state), ['failure']);

    const malformedFailureCalls = [];
    await assert.rejects(() => contract.publishValidatedTerminalStatus({
        createStatus: async request => {
            malformedFailureCalls.push(request);
            if (request.state === 'failure') {
                return { data: { id: 804, state: 'failure', context: CONTEXT,
                    target_url: OWN_TARGET } };
            }
            return { data: { id: 805, state: 'pending', context: CONTEXT,
                target_url: OWN_TARGET, creator: creator() } };
        },
        request: { owner: 'Krilliac', repo: 'SparkEngine', sha: SHA },
        state: 'failure',
        context: CONTEXT,
        targetUrl: OWN_TARGET,
        failureDescription: 'failed',
        pendingDescription: 'uncertain'
    }));
    assert.deepStrictEqual(
        malformedFailureCalls.map(request => request.state),
        ['failure', 'pending']
    );

    const malformedCalls = [];
    await assert.rejects(() => contract.publishValidatedTerminalStatus({
        createStatus: async request => {
            malformedCalls.push(request);
            if (request.state === 'success') {
                return { data: { id: 801, state: 'success', context: CONTEXT,
                    target_url: OWN_TARGET } };
            }
            return { data: { id: 802, state: 'pending', context: CONTEXT,
                target_url: OWN_TARGET, creator: creator() } };
        },
        request: { owner: 'Krilliac', repo: 'SparkEngine', sha: SHA },
        state: 'success',
        context: CONTEXT,
        targetUrl: OWN_TARGET,
        successDescription: 'passed',
        pendingDescription: 'uncertain'
    }));
    assert.deepStrictEqual(malformedCalls.map(request => request.state), ['success', 'pending']);

    for (const state of ['success', 'failure']) {
        const requests = [];
        const limitError = Object.assign(new Error('status bucket exhausted'), {
            status: 422,
            response: { data: { errors:
                'Validation failed: This SHA and context has reached the maximum number of statuses.' } }
        });
        await assert.rejects(() => contract.publishValidatedTerminalStatus({
            createStatus: async request => { requests.push(request); throw limitError; },
            request: { owner: 'Krilliac', repo: 'SparkEngine', sha: SHA },
            state, context: CONTEXT, targetUrl: OWN_TARGET,
            successDescription: 'passed', failureDescription: 'failed', pendingDescription: 'uncertain'
        }), error => error === limitError);
        assert.deepStrictEqual(requests.map(request => request.state), [state],
            'A definitively exhausted bucket must fail without another POST');
    }

    for (const status of [422, 503]) {
        const requests = [];
        const originalError = Object.assign(new Error('other response'), {
            status, response: { data: { errors: 'unrelated or uncertain error' } }
        });
        await assert.rejects(() => contract.publishValidatedTerminalStatus({
            createStatus: async request => {
                requests.push(request);
                if (requests.length === 1) throw originalError;
                return { data: { id: 900, state: 'pending', context: CONTEXT,
                    target_url: OWN_TARGET, creator: creator() } };
            },
            request: { owner: 'Krilliac', repo: 'SparkEngine', sha: SHA },
            state: 'success', context: CONTEXT, targetUrl: OWN_TARGET,
            successDescription: 'passed', pendingDescription: 'uncertain'
        }), error => error === originalError);
        assert.deepStrictEqual(requests.map(request => request.state), ['success', 'pending'],
            'Unrecognized errors must retain the existing fail-closed recovery');
    }

    console.log('trusted aggregate commit-status response contracts passed');
})().catch(error => {
    console.error(error);
    process.exitCode = 1;
});
