int fib(int n){
    if (n <= 1) return n; 

    return fib(n - 1) + fib(n - 2);
}


int main(){
    int sum = 0;
    int ctr = 0;

    while(sum < 100){
        sum += fib(ctr++);
    }

    return 0;
}