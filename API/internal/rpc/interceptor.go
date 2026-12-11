package rpc

import (
	"context"
	"fmt"
	"strings"

	"github.com/ArmchairDevelopers/Kyber/API/pkg/db"
	"github.com/ArmchairDevelopers/Kyber/API/pkg/featureflags"
	"github.com/ArmchairDevelopers/Kyber/API/pkg/logger"
	grpc_middleware "github.com/grpc-ecosystem/go-grpc-middleware/v2"
	"go.uber.org/zap"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/status"
)

type AuthHandler struct {
	store *db.Store
}

func NewAuthHandler(store *db.Store) *AuthHandler {
	return &AuthHandler{
		store: store,
	}
}

func (a *AuthHandler) NewAuthInterceptor() grpc.UnaryServerInterceptor {
	return func(ctx context.Context, req interface{}, info *grpc.UnaryServerInfo, handler grpc.UnaryHandler) (resp any, err error) {
		service := strings.Split(info.FullMethod, "/")[1]
		if (!authMethods[fmt.Sprintf("/%s", service)] && !authMethods[info.FullMethod]) && (!optionalAuthMethods[info.FullMethod] && !optionalAuthMethods[fmt.Sprintf("/%s", service)]) {
			return handler(ctx, req)
		}

		md, ok := metadata.FromIncomingContext(ctx)
		if !ok {
			return nil, status.Error(codes.Unauthenticated, "missing metadata")
		}

		tokens := md.Get("authorization")
		if len(tokens) == 0 {
			if optionalAuthMethods[info.FullMethod] {
				return handler(ctx, req)
			}

			return nil, status.Error(codes.Unauthenticated, "missing token")
		}

		token := tokens[0]

		user, err := a.store.Users.GetByToken(ctx, token)
		if err != nil {
			logger.L().Error("Failed to get user by token", zap.Error(err))
			return nil, status.Error(codes.Internal, "Failed to get user by token")
		}

		if user == nil {
			return nil, status.Error(codes.Unauthenticated, "Invalid token")
		}

		setSentryUser(ctx, user)
		ctx = context.WithValue(ctx, "user", user)

		return handler(ctx, req)
	}
}

func (a *AuthHandler) NewAuthStreamInterceptor() grpc.StreamServerInterceptor {
	return func(srv any, stream grpc.ServerStream, info *grpc.StreamServerInfo, handler grpc.StreamHandler) error {
		service := strings.Split(info.FullMethod, "/")[1]
		if (!authMethods[fmt.Sprintf("/%s", service)] && !authMethods[info.FullMethod]) && (!optionalAuthMethods[info.FullMethod] && !optionalAuthMethods[fmt.Sprintf("/%s", service)]) {
			return handler(srv, stream)
		}

		md, ok := metadata.FromIncomingContext(stream.Context())
		if !ok {
			return status.Error(codes.Unauthenticated, "missing metadata")
		}

		tokens := md.Get("authorization")
		if len(tokens) == 0 {
			if optionalAuthMethods[info.FullMethod] {
				return handler(srv, stream)
			}

			return status.Error(codes.Unauthenticated, "missing token")
		}

		token := tokens[0]

		user, err := a.store.Users.GetByToken(stream.Context(), token)
		if err != nil {
			logger.L().Error("Failed to get user by token", zap.Error(err))
			return status.Error(codes.Internal, "Failed to get user by token")
		}

		if user == nil {
			return status.Error(codes.Unauthenticated, "Invalid token")
		}

		setSentryUser(stream.Context(), user)
		ctx := context.WithValue(stream.Context(), "user", user)
		wrapped := grpc_middleware.WrapServerStream(stream)
		wrapped.WrappedContext = ctx

		return handler(srv, wrapped)
	}
}

func NewFeatureInterceptor(flags *featureflags.Flags) grpc.UnaryServerInterceptor {
	return func(ctx context.Context, req interface{}, info *grpc.UnaryServerInfo, handler grpc.UnaryHandler) (resp any, err error) {
		if feature, ok := featureMethods[info.FullMethod]; ok && !flags.Enabled(feature) {
			return nil, status.Error(codes.Unavailable, "This feature is temporarily disabled")
		}

		return handler(ctx, req)
	}
}

var featureMethods = map[string]featureflags.Feature{
	"/kyber_api.Party/InvitePlayer":    featureflags.Parties,
	"/kyber_api.Party/AcceptInvite":    featureflags.Parties,
	"/kyber_api.Party/StartJoinGame":   featureflags.Parties,
	"/kyber_api.ServerQueue/JoinQueue": featureflags.Queues,
}

var optionalAuthMethods = map[string]bool{
	"/kyber_api.Launcher/DownloadUrl": true,
}

var authMethods = map[string]bool{
	"/kyber_api.Authentication/UnlinkPatreonAccount": true,
	"/kyber_api.Authentication/UnlinkDiscordAccount": true,
	"/kyber_api.Authentication/Verify":               true,
	"/kyber_api.Authentication/ResetToken":           true,
	"/kyber_api.ServerBrowser/UploadModImages":       true,
	"/kyber_api.ClientServer/CreateJoinToken":        true,
	"/kyber_api.ServerBrowser/CanJoinServer":         true,
	"/kyber_api.ServerBrowser/UpdateServer":          true,
	"/kyber_api.ServerBrowser/RegisterServer":        true,
	"/kyber_api.ReportService/ListReports":           true,
	"/kyber_api.ReportService/GetUserReports":        true,
	"/kyber_api.ReportService/UpdateStatus":          true,
	"/kyber_api.ReportService/ApproveReports":        true,
	"/kyber_api.ReportService/RejectReport":          true,
	"/kyber_api.Statistics/UpdateStats":              true,
	"/kyber_api.Launcher/UploadMod":                  true,
	"/kyber_api.ServerManagement":                    true,
	"/kyber_api.ReportService":                       true,
	"/kyber_api.Party":                               true,
	"/kyber_api.ServerQueue":                         true,
	"/kyber_api.Voip":                                true,
}
