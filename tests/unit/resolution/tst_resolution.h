// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
class ResolutionTest : public QObject {
    Q_OBJECT
private slots:
    void onDemandRows();
    void onDemandEvictionDeletesResolver();
    void onDemandReplacementAndRollback();
    void multipleSchemaCheckListsAggregate();
    void orderedCheckResultsAndMalformedFields();
    void childPublishesBeforeTemplateParent();
    void registeredBridgesReleaseAfterDisposalNotification();
    void portsKeepUpstreamAssertions();
    void placeholderGenerationsAndMetadata();
    void repeatedDefinitionAtDifferentScopes();
    void functionStreamAndMetadataFanout();
    void engineWrappersAndDeferredDeletion();
    void teardownInsideModelNotification();
    void checksSeverityAndInvocationTime();
    void nestedSchemaSlotsAndCapabilities();
    void placeholderReplacementModelAndRootRemoval();
    void scenarios_data();
    void scenarios();
    void staleCapabilitiesAndCleanupOrder();
    void actionReplacementInsideBatch_data();
    void actionReplacementInsideBatch();
    void reentrantWriteAndDeleteSurface();
    void resolverDestroyedInsideCallback();
    void actionDeletesOwnSurfaceAndActivation();
    void modelsAndIndexedTemplateIdentity();
    void explicitMovesAndDuplicateReferences();
    void metadataIndependentAndSharedMountLedger();
    void releaseBenchmarks();
    void mountLimitRecovery();
    void initialMountLimitRecovery();
    void aggregateFormattedText();
    void aggregateGeneratedText_data();
    void aggregateGeneratedText();
    void borrowedTextIsFree();
    void deepPartialMountRollback();
    void rolledBackRetiredNodeRefreshes();
    void listenerFailureRollback();
    void partialNodeLimitRollback();
    void headlessGeneratedTextBudget();
    void explicitEvaluationPasses();
    void largeArrayBesideCalls();
};
