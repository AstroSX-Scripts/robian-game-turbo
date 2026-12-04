package top.niunaijun.blackbox.fake.service;

import android.app.job.JobInfo;
import android.content.Context;
import android.os.IBinder;

import java.lang.reflect.Method;

import black.android.app.job.BRIJobSchedulerStub;
import black.android.os.BRServiceManager;
import top.niunaijun.blackbox.BlackBoxCore;
import top.niunaijun.blackbox.app.BActivityThread;
import top.niunaijun.blackbox.fake.hook.BinderInvocationStub;
import top.niunaijun.blackbox.fake.hook.MethodHook;
import top.niunaijun.blackbox.fake.hook.ProxyMethod;
import top.niunaijun.blackbox.utils.Slog;
import top.niunaijun.blackbox.utils.UIDSpoofingHelper;


public class IJobServiceProxy extends BinderInvocationStub {
    public static final String TAG = "JobServiceStub";

    public IJobServiceProxy() {
        super(BRServiceManager.get().getService(Context.JOB_SCHEDULER_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder jobScheduler = BRServiceManager.get().getService("jobscheduler");
        return BRIJobSchedulerStub.get().asInterface(jobScheduler);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.JOB_SCHEDULER_SERVICE);
    }

    private static int argumentIndex(Method method, Object[] args, Class<?> type) {
        if (args == null) return -1;
        Class<?>[] types = method.getParameterTypes();
        for (int i = 0; i < Math.min(types.length, args.length); i++) {
            if (types[i] == type && args[i] != null) return i;
        }
        return -1;
    }

    @ProxyMethod("schedule")
    public static class Schedule extends MethodHook {
        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int index = argumentIndex(method, args, JobInfo.class);
            if (index < 0 || !(args[index] instanceof JobInfo)) {
                Slog.w(TAG, "Schedule: no JobInfo for " + method.toGenericString());
                return android.app.job.JobScheduler.RESULT_FAILURE;
            }
            JobInfo proxy;
            try {
                proxy = BlackBoxCore.getBJobManager().schedule((JobInfo) args[index]);
            } catch (Exception error) {
                Slog.e(TAG, "Schedule: virtual job registration failed", error);
                return android.app.job.JobScheduler.RESULT_FAILURE;
            }
            if (proxy == null) return android.app.job.JobScheduler.RESULT_FAILURE;
            Object[] forwarded = args.clone();
            forwarded[index] = proxy;
            return method.invoke(who, forwarded);
        }
    }

    @ProxyMethod("cancel")
    public static class Cancel extends MethodHook {
        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            try {
                int index = argumentIndex(method, args, int.class);
                Integer jobId = index < 0 ? null : (Integer) args[index];
                if (jobId == null) {
                    Slog.w(TAG, "Cancel: JobId is null");
                    return method.invoke(who, args);
                }
                
                args[index] = BlackBoxCore.getBJobManager()
                        .cancel(BActivityThread.getAppConfig().processName, jobId);
                return method.invoke(who, args);
            } catch (Exception e) {
                Slog.e(TAG, "Cancel: Error canceling job", e);
                return method.invoke(who, args);
            }
        }
    }

    @ProxyMethod("cancelAll")
    public static class CancelAll extends MethodHook {
        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            try {
                BlackBoxCore.getBJobManager().cancelAll(BActivityThread.getAppConfig().processName);
                return method.invoke(who, args);
            } catch (Exception e) {
                Slog.e(TAG, "CancelAll: Error canceling all jobs", e);
                return method.invoke(who, args);
            }
        }
    }

    @ProxyMethod("enqueue")
    public static class Enqueue extends MethodHook {
        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int index = argumentIndex(method, args, JobInfo.class);
            if (index < 0 || !(args[index] instanceof JobInfo)) {
                Slog.w(TAG, "Enqueue: no JobInfo for " + method.toGenericString());
                return android.app.job.JobScheduler.RESULT_FAILURE;
            }
            JobInfo proxy;
            try {
                proxy = BlackBoxCore.getBJobManager().schedule((JobInfo) args[index]);
            } catch (Exception error) {
                Slog.e(TAG, "Enqueue: virtual job registration failed", error);
                return android.app.job.JobScheduler.RESULT_FAILURE;
            }
            if (proxy == null) return android.app.job.JobScheduler.RESULT_FAILURE;
            Object[] forwarded = args.clone();
            forwarded[index] = proxy;
            return method.invoke(who, forwarded);
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }
}
