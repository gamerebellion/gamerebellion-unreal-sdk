#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class FGRWindowModel;

/**
 * The MCP tab: whether Claude Code can work on this project (as Claude Code reports it),
 * Connect / Reconnect, the two servers with Copy config for other agents, and a warning
 * when this editor's bridge or the relay is missing.
 */
class SGRMcpTab : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGRMcpTab) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<FGRWindowModel>& InModel);

private:
	TSharedRef<SWidget> BuildAgents();
	TSharedRef<SWidget> BuildServers();

	TSharedPtr<FGRWindowModel> Model;
};
